// A minimal PortAudio-based live voice changer example for macOS.
// - Captures mic input, analyzes in a worker thread using WORLD,
//   modifies F0/formants, and streams synthesized audio in real time.
// - This is a simplified sample for demonstration; not hard real-time safe.

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <termios.h>
#include <unistd.h>
#include <sys/select.h>

#include <portaudio.h>
#include "audioio.h"

#include "world/cheaptrick.h"
#include "world/d4c.h"
#include "world/dio.h"
#include "world/harvest.h"
#include "world/stonemask.h"
#include "world/matlabfunctions.h"
#include "world/synthesisrealtime.h"

struct Chunk {
  int fs;
  int f0_length;
  int fft_size;
  double** spectrogram;    // [f0_length][fft_size/2+1]
  double** aperiodicity;  // [f0_length][fft_size/2+1]
  std::vector<double> f0; // length f0_length
};

struct AppState {
  // Audio & synthesis
  int fs = 48000;
  int frames_per_buffer = 64;   // Will match PortAudio buffer size
  double frame_period_ms = 5.0; // WORLD frame period [ms]
  int fft_size = 0;             // Determined from fs and options
  WorldSynthesizer synth{};

  // Parameters (live adjustable) — default to male->female preset
  std::atomic<double> pitch_ratio{1.35};     // F0 multiplier (default ~+5–6 semitones)
  std::atomic<double> formant_ratio{1.15};   // Spectral warp ratio (default +15%)

  // Worker coordination
  std::deque<float> input_fifo; // mic input (mono float)
  std::mutex mtx;
  std::condition_variable cv;
  std::atomic<bool> running{true};
  std::thread worker;

  // For freeing chunks after consumed by synthesizer
  std::mutex chunks_mtx;
  struct OwnedChunk { long id; Chunk data; std::chrono::steady_clock::time_point enq; };
  std::deque<OwnedChunk> pending_chunks; // in order of AddParameters
  std::atomic<long> next_chunk_id{0};

  // Live stats
  std::atomic<uint64_t> out_samples{0};
  std::atomic<long> synth_backlog_samples{0};
  std::atomic<size_t> input_fifo_samples{0};
  std::atomic<double> device_io_ms{0.0};
  std::atomic<double> last_chunk_latency_ms{0.0};
  int chunk_ms_cfg = 60;
  int chunk_samples_cfg = 0;
  std::thread stats;
  std::thread ui;
  // Compare/record
  std::atomic<bool> bypass{true}; // start in bypass ON by default
  std::atomic<bool> rec_in{false};
  std::atomic<bool> rec_out{false};
  std::vector<double> rec_in_buf;
  std::vector<double> rec_out_buf;
  std::mutex rec_in_mtx;
  std::mutex rec_out_mtx;

  // Latency cap (drop policy) and evaluation
  std::atomic<int> latency_cap_ms{300};
  std::atomic<uint64_t> dropped_chunks{0};
  std::atomic<uint64_t> over_cap_events{0};
  std::chrono::steady_clock::time_point start_time{std::chrono::steady_clock::now()};
  std::atomic<bool> auto_tune{false};
  std::mutex agg_mtx;
  double agg_sum_rtf{0.0};
  double agg_sum_latency{0.0};
  double agg_max_latency{0.0};
  double agg_sum_backlog{0.0};
  double agg_max_backlog{0.0};
  uint64_t agg_n{0};
};

static void free_chunk(Chunk& c) {
  if (c.spectrogram) {
    for (int i = 0; i < c.f0_length; ++i) delete[] c.spectrogram[i];
    delete[] c.spectrogram;
    c.spectrogram = nullptr;
  }
  if (c.aperiodicity) {
    for (int i = 0; i < c.f0_length; ++i) delete[] c.aperiodicity[i];
    delete[] c.aperiodicity;
    c.aperiodicity = nullptr;
  }
}

// Simple spectral warp similar to test/ParameterModification
static void apply_formant_warp(Chunk& chunk, double ratio) {
  if (ratio == 1.0) return;
  const int fft_size = chunk.fft_size;
  const int fs = chunk.fs;
  const int len = chunk.f0_length;
  std::vector<double> freq_axis1(fft_size);
  std::vector<double> freq_axis2(fft_size);
  std::vector<double> spectrum1(fft_size);
  std::vector<double> spectrum2(fft_size);
  for (int i = 0; i <= fft_size / 2; ++i) {
    freq_axis1[i] = ratio * i / fft_size * fs;
    freq_axis2[i] = static_cast<double>(i) / fft_size * fs;
  }
  for (int i = 0; i < len; ++i) {
    for (int j = 0; j <= fft_size / 2; ++j) spectrum1[j] = log(chunk.spectrogram[i][j]);
    interp1(freq_axis1.data(), spectrum1.data(), fft_size / 2 + 1,
            freq_axis2.data(), fft_size / 2 + 1, spectrum2.data());
    for (int j = 0; j <= fft_size / 2; ++j) chunk.spectrogram[i][j] = exp(spectrum2[j]);
    if (ratio >= 1.0) continue;
    for (int j = static_cast<int>(fft_size / 2.0 * ratio); j <= fft_size / 2; ++j)
      chunk.spectrogram[i][j] = chunk.spectrogram[i][static_cast<int>(fft_size / 2.0 * ratio) - 1];
  }
}

static Chunk analyze_block(const double* x, int x_length, int fs, double frame_period_ms) {
  Chunk out{};
  out.fs = fs;
  // F0 estimation
#if defined(USE_HARVEST)
  HarvestOption hopt{};
  InitializeHarvestOption(&hopt);
  hopt.frame_period = frame_period_ms;
  hopt.f0_floor = 40.0;
  int f0_length = GetSamplesForHarvest(fs, x_length, frame_period_ms);
  out.f0.assign(f0_length, 0.0);
  std::vector<double> t(f0_length);
  Harvest(x, x_length, fs, &hopt, t.data(), out.f0.data());
#else
  DioOption dopt{};
  InitializeDioOption(&dopt);
  dopt.frame_period = frame_period_ms;
  dopt.f0_floor = 40.0;
  dopt.speed = 2;
  dopt.allowed_range = 0.1;
  int f0_length = GetSamplesForDIO(fs, x_length, frame_period_ms);
  out.f0.assign(f0_length, 0.0);
  std::vector<double> t(f0_length);
  std::vector<double> refined_f0(f0_length);
  Dio(x, x_length, fs, &dopt, t.data(), out.f0.data());
  StoneMask(x, x_length, fs, t.data(), out.f0.data(), f0_length, refined_f0.data());
  out.f0.swap(refined_f0);
#endif

  // CheapTrick (spectral envelope)
  CheapTrickOption copt{};
  InitializeCheapTrickOption(fs, &copt);
  copt.f0_floor = 71.0;
  copt.fft_size = GetFFTSizeForCheapTrick(fs, &copt);
  out.fft_size = GetFFTSizeForCheapTrick(fs, &copt);

  out.spectrogram = new double*[f0_length];
  for (int i = 0; i < f0_length; ++i) out.spectrogram[i] = new double[out.fft_size / 2 + 1];
  CheapTrick(x, x_length, fs, t.data(), out.f0.data(), f0_length, &copt, out.spectrogram);

  // D4C (aperiodicity)
  D4COption d4opt{};
  InitializeD4COption(&d4opt);
  d4opt.threshold = 0.85;
  out.aperiodicity = new double*[f0_length];
  for (int i = 0; i < f0_length; ++i) out.aperiodicity[i] = new double[out.fft_size / 2 + 1];
  D4C(x, x_length, fs, t.data(), out.f0.data(), f0_length, out.fft_size, &d4opt, out.aperiodicity);

  out.f0_length = f0_length;
  return out;
}

static int pa_callback(const void* input, void* output,
                       unsigned long frameCount,
                       const PaStreamCallbackTimeInfo* timeInfo,
                       PaStreamCallbackFlags,
                       void* userData) {
  auto* app = reinterpret_cast<AppState*>(userData);

  // Enqueue input
  if (input) {
    const float* in = reinterpret_cast<const float*>(input);
    std::lock_guard<std::mutex> lk(app->mtx);
    app->input_fifo.insert(app->input_fifo.end(), in, in + frameCount);
    app->input_fifo_samples.store(app->input_fifo.size());
    if (app->rec_in.load(std::memory_order_relaxed)) {
      std::lock_guard<std::mutex> rl(app->rec_in_mtx);
      app->rec_in_buf.reserve(app->rec_in_buf.size() + frameCount);
      for (unsigned long i = 0; i < frameCount; ++i)
        app->rec_in_buf.push_back(static_cast<double>(in[i]));
    }
  }
  app->cv.notify_one();

  float* out = reinterpret_cast<float*>(output);
  unsigned long produced = 0;
  while (produced < frameCount) {
    if (app->bypass.load(std::memory_order_relaxed)) {
      const float* in = reinterpret_cast<const float*>(input);
      for (; produced < frameCount; ++produced) out[produced] = in ? in[produced] : 0.0f;
      break;
    }
    if (Synthesis2(&app->synth) == 0) {
      // No data: output silence for remaining frames
      for (; produced < frameCount; ++produced) out[produced] = 0.0f;
      break;
    }
    const int n = app->frames_per_buffer;
    const int to_copy = static_cast<int>(std::min<unsigned long>(n, frameCount - produced));
    for (int i = 0; i < to_copy; ++i) out[produced + i] = static_cast<float>(app->synth.buffer[i]);
    if (app->rec_out.load(std::memory_order_relaxed)) {
      std::lock_guard<std::mutex> rl(app->rec_out_mtx);
      app->rec_out_buf.reserve(app->rec_out_buf.size() + to_copy);
      for (int i = 0; i < to_copy; ++i)
        app->rec_out_buf.push_back(static_cast<double>(app->synth.buffer[i]));
    }
    produced += to_copy;

    // Try to free consumed chunks (based on synth.current_pointer2)
    {
      std::lock_guard<std::mutex> gl(app->chunks_mtx);
      while (!app->pending_chunks.empty()) {
        auto& front = app->pending_chunks.front();
        long front_id = front.id;
        if (front_id < app->synth.current_pointer2) {
          auto now = std::chrono::steady_clock::now();
          double ms = std::chrono::duration<double, std::milli>(now - front.enq).count();
          app->last_chunk_latency_ms.store(ms, std::memory_order_relaxed);
          free_chunk(front.data);
          app->pending_chunks.pop_front();
        } else {
          break;
        }
      }
    }
  }
  // Update stats after this callback
  app->out_samples.fetch_add(produced, std::memory_order_relaxed);
  long backlog = static_cast<long>(app->synth.last_location - app->synth.synthesized_sample);
  if (backlog < 0) backlog = 0;
  app->synth_backlog_samples.store(backlog, std::memory_order_relaxed);
  if (timeInfo) {
    double io_ms = (timeInfo->outputBufferDacTime - timeInfo->inputBufferAdcTime) * 1000.0;
    if (io_ms > 0 && io_ms < 1000.0) app->device_io_ms.store(io_ms, std::memory_order_relaxed);
  }
  return paContinue;
}

static void analysis_worker(AppState* app, int chunk_ms) {
  int chunk_samples = (app->fs * chunk_ms) / 1000;
  app->chunk_ms_cfg = chunk_ms;
  app->chunk_samples_cfg = chunk_samples;
  std::vector<float> local;
  local.reserve(chunk_samples * 2);
  std::vector<double> x;
  while (app->running.load()) {
    // Reflect runtime chunk_ms changes
    int cur_ms = app->chunk_ms_cfg;
    int desired_samples = (app->fs * cur_ms) / 1000;
    if (desired_samples != chunk_samples) {
      chunk_samples = desired_samples;
      app->chunk_samples_cfg = chunk_samples;
      local.reserve(chunk_samples * 2);
    }
    {
      std::unique_lock<std::mutex> lk(app->mtx);
      app->cv.wait(lk, [&]{ return !app->running.load() || app->input_fifo.size() >= (size_t)chunk_samples; });
      if (!app->running.load()) break;
      const size_t n = std::min(app->input_fifo.size(), (size_t)chunk_samples);
      local.assign(app->input_fifo.begin(), app->input_fifo.begin() + n);
      app->input_fifo.erase(app->input_fifo.begin(), app->input_fifo.begin() + n);
    }

  // Convert to double
  x.resize(local.size());
  for (size_t i = 0; i < local.size(); ++i) x[i] = static_cast<double>(local[i]);

    // Analyze
    Chunk c = analyze_block(x.data(), static_cast<int>(x.size()), app->fs, app->frame_period_ms);

    // Ensure fft_size consistent and synthesizer initialized accordingly
    if (app->fft_size == 0) app->fft_size = c.fft_size;

    // Modify parameters (live adjustable)
    double pr = app->pitch_ratio.load(std::memory_order_relaxed);
    for (int i = 0; i < c.f0_length; ++i) c.f0[i] *= pr;
    double fr = app->formant_ratio.load(std::memory_order_relaxed);
    apply_formant_warp(c, fr);

    // Latency cap: drop new chunk if backlog exceeds cap
    long backlog_samples = app->synth_backlog_samples.load(std::memory_order_relaxed);
    double backlog_ms = 1000.0 * static_cast<double>(backlog_samples) / static_cast<double>(app->fs);
    int cap = app->latency_cap_ms.load(std::memory_order_relaxed);
    if (backlog_ms > static_cast<double>(cap)) {
      free_chunk(c);
      app->dropped_chunks.fetch_add(1, std::memory_order_relaxed);
      app->over_cap_events.fetch_add(1, std::memory_order_relaxed);
      // brief backoff to let synth catch up
      std::this_thread::sleep_for(std::chrono::milliseconds(app->frames_per_buffer * 1000 / app->fs));
      continue;
    }

    // Add to synthesizer
    if (c.fft_size != app->fft_size) {
      // Skip chunk if fft_size changed unexpectedly
      free_chunk(c);
      continue;
    }

    if (!app->running.load()) { free_chunk(c); break; }

    if (AddParameters(c.f0.data(), c.f0_length, c.spectrogram, c.aperiodicity, &app->synth) == 1) {
      std::lock_guard<std::mutex> gl(app->chunks_mtx);
      AppState::OwnedChunk oc{app->next_chunk_id.fetch_add(1), std::move(c), std::chrono::steady_clock::now()};
      app->pending_chunks.push_back(std::move(oc));
    } else {
      // Queue full; drop (or retry) — here we drop to keep callback flowing.
      free_chunk(c);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
}

static void stats_worker(AppState* app) {
  using clock = std::chrono::steady_clock;
  auto last = clock::now();
  uint64_t prev_out = 0;
  while (app->running.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    auto now = clock::now();
    double dt = std::chrono::duration<double>(now - last).count();
    last = now;

    uint64_t out = app->out_samples.load(std::memory_order_relaxed);
    uint64_t delta = out - prev_out; prev_out = out;
    double rtf = (dt > 0.0) ? (static_cast<double>(delta) / dt) / static_cast<double>(app->fs) : 0.0;

    size_t inq = app->input_fifo_samples.load(std::memory_order_relaxed);
    long backlog = app->synth_backlog_samples.load(std::memory_order_relaxed);
    double inq_ms = 1000.0 * static_cast<double>(inq) / static_cast<double>(app->fs);
    double backlog_ms = 1000.0 * static_cast<double>(backlog) / static_cast<double>(app->fs);
    double io_ms = app->device_io_ms.load(std::memory_order_relaxed);
    if (io_ms <= 0) io_ms = 1000.0 * static_cast<double>(app->frames_per_buffer) / static_cast<double>(app->fs);

    // Rough latency estimate: chunk + synth backlog + IO buffer
    double est_latency_ms = static_cast<double>(app->chunk_ms_cfg) + backlog_ms + io_ms;

    double chunk_lat = app->last_chunk_latency_ms.load(std::memory_order_relaxed);
    std::printf("[stats] RTF=%.2fx, Lat≈%.1fms (chunk=%dms, synthQ=%.1fms, io=%.1fms, inQ=%.1fms, chunkLat=%.1fms)\n",
                rtf, est_latency_ms, app->chunk_ms_cfg, backlog_ms, io_ms, inq_ms, chunk_lat);
    std::fflush(stdout);

    // Aggregate for final evaluation
    {
      std::lock_guard<std::mutex> lk(app->agg_mtx);
      app->agg_sum_rtf += rtf;
      app->agg_sum_latency += est_latency_ms;
      app->agg_max_latency = std::max(app->agg_max_latency, est_latency_ms);
      app->agg_sum_backlog += backlog_ms;
      app->agg_max_backlog = std::max(app->agg_max_backlog, backlog_ms);
      app->agg_n += 1;
    }

    // Simple auto tuning (toggle with 'a')
    if (app->auto_tune.load(std::memory_order_relaxed)) {
      // Aim: keep RTF >= 1.1 and latency bounded; nudge chunk_ms and cap
      if (rtf < 1.05 && app->chunk_ms_cfg < 400) {
        app->chunk_ms_cfg += 10;
        std::printf("[auto] increase chunk_ms -> %d\n", app->chunk_ms_cfg);
      } else if (rtf > 1.30 && est_latency_ms > 200.0 && app->chunk_ms_cfg > 40) {
        app->chunk_ms_cfg -= 10;
        std::printf("[auto] decrease chunk_ms -> %d\n", app->chunk_ms_cfg);
      }
      int cap = app->latency_cap_ms.load();
      if (backlog_ms > cap * 0.9 && cap < 10000) {
        cap += 100; app->latency_cap_ms.store(cap);
        std::printf("[auto] increase cap_ms -> %d\n", cap);
      } else if (backlog_ms < cap * 0.5 && cap > 300) {
        cap -= 100; app->latency_cap_ms.store(cap);
        std::printf("[auto] decrease cap_ms -> %d\n", cap);
      }
    }
  }
}

static void set_stdin_raw(bool enable) {
  static struct termios oldt;
  static bool saved = false;
  if (enable) {
    struct termios newt;
    tcgetattr(STDIN_FILENO, &oldt);
    newt = oldt;
    newt.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &newt);
    saved = true;
  } else if (saved) {
    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
  }
}

static void ui_worker(AppState* app) {
  set_stdin_raw(true);
  std::printf("[keys] q:quit  z/x:pitch -/+  c/v:formant -/+  n/m:chunk_ms -/+  g/h:cap -/+  a:auto  b:bypass  i:rec_in  o:rec_out  r:reset\n");
  while (app->running.load()) {
    fd_set rfds; FD_ZERO(&rfds); FD_SET(STDIN_FILENO, &rfds);
    struct timeval tv {1, 0};
    int rv = select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv);
    if (rv > 0 && FD_ISSET(STDIN_FILENO, &rfds)) {
      char ch;
      if (read(STDIN_FILENO, &ch, 1) == 1) {
        if (ch == 'q') { app->running.store(false); break; }
        else if (ch == 'z') { double p=app->pitch_ratio.load(); p = std::max(0.5, p - 0.02); app->pitch_ratio.store(p); std::printf("[pitch] %.2f\n", p); }
        else if (ch == 'x') { double p=app->pitch_ratio.load(); p = std::min(3.0, p + 0.02); app->pitch_ratio.store(p); std::printf("[pitch] %.2f\n", p); }
        else if (ch == 'c') { double f=app->formant_ratio.load(); f = std::max(0.6, f - 0.02); app->formant_ratio.store(f); std::printf("[formant] %.2f\n", f); }
        else if (ch == 'v') { double f=app->formant_ratio.load(); f = std::min(1.6, f + 0.02); app->formant_ratio.store(f); std::printf("[formant] %.2f\n", f); }
        else if (ch == 'n') { int ms = std::max(20, app->chunk_ms_cfg - 10); app->chunk_ms_cfg = ms; std::printf("[chunk_ms] %d\n", ms); }
        else if (ch == 'm') { int ms = std::min(400, app->chunk_ms_cfg + 10); app->chunk_ms_cfg = ms; std::printf("[chunk_ms] %d\n", ms); }
        else if (ch == 'g') { int cap = std::max(100, app->latency_cap_ms.load() - 100); app->latency_cap_ms.store(cap); std::printf("[cap_ms] %d\n", cap); }
        else if (ch == 'h') { int cap = std::min(10000, app->latency_cap_ms.load() + 100); app->latency_cap_ms.store(cap); std::printf("[cap_ms] %d\n", cap); }
        else if (ch == 'a') { bool v=!app->auto_tune.load(); app->auto_tune.store(v); std::printf("[auto] %s\n", v?"ON":"OFF"); }
        else if (ch == 'b') { bool v=!app->bypass.load(); app->bypass.store(v); std::printf("[bypass] %s\n", v?"ON":"OFF"); }
        else if (ch == 'i') { bool v=!app->rec_in.load(); app->rec_in.store(v); if (v) { std::lock_guard<std::mutex> lk(app->rec_in_mtx); app->rec_in_buf.reserve(app->fs * 120); } std::printf("[rec_in] %s\n", v?"ON":"OFF"); }
        else if (ch == 'o') { bool v=!app->rec_out.load(); app->rec_out.store(v); if (v) { std::lock_guard<std::mutex> lk(app->rec_out_mtx); app->rec_out_buf.reserve(app->fs * 120); } std::printf("[rec_out] %s\n", v?"ON":"OFF"); }
        else if (ch == 'r') { app->pitch_ratio.store(1.0); app->formant_ratio.store(1.0); std::printf("[reset] pitch=1.00 formant=1.00\n"); }
        std::fflush(stdout);
      }
    }
  }
  set_stdin_raw(false);
}

int main(int argc, char** argv) {
  AppState app;

  // Parse arguments: [pitch=1.0] [formant=1.0] [fs=48000] [buffer=64] [chunk_ms=60]
  int argi = 1;
  if (argi < argc) app.pitch_ratio = std::atof(argv[argi++]);
  if (argi < argc) app.formant_ratio = std::atof(argv[argi++]);
  if (argi < argc) app.fs = std::atoi(argv[argi++]);
  if (argi < argc) app.frames_per_buffer = std::atoi(argv[argi++]);
  int chunk_ms = 60; if (argi < argc) chunk_ms = std::atoi(argv[argi++]);
  if (argi < argc) app.latency_cap_ms = std::atoi(argv[argi++]);

  // Initialize synth (fft_size computed lazily on first analysis, but we need a value now).
  // Use typical default for 48kHz with q1 default; will be reconciled when analysis runs.
  int tmp_fft_size;
  {
    CheapTrickOption copt{}; InitializeCheapTrickOption(app.fs, &copt);
    tmp_fft_size = GetFFTSizeForCheapTrick(app.fs, &copt);
  }
  InitializeSynthesizer(app.fs, app.frame_period_ms, tmp_fft_size, app.frames_per_buffer, 100, &app.synth);

  // Start PortAudio
  PaError err = Pa_Initialize();
  if (err != paNoError) { std::fprintf(stderr, "PortAudio init error: %s\n", Pa_GetErrorText(err)); return 1; }

  PaStream* stream = nullptr;
  PaStreamParameters inParams{}; inParams.device = Pa_GetDefaultInputDevice();
  if (inParams.device == paNoDevice) { std::fprintf(stderr, "No default input device.\n"); return 1; }
  inParams.channelCount = 1; inParams.sampleFormat = paFloat32; inParams.suggestedLatency = Pa_GetDeviceInfo(inParams.device)->defaultLowInputLatency; inParams.hostApiSpecificStreamInfo = nullptr;
  PaStreamParameters outParams{}; outParams.device = Pa_GetDefaultOutputDevice();
  if (outParams.device == paNoDevice) { std::fprintf(stderr, "No default output device.\n"); return 1; }
  outParams.channelCount = 1; outParams.sampleFormat = paFloat32; outParams.suggestedLatency = Pa_GetDeviceInfo(outParams.device)->defaultLowOutputLatency; outParams.hostApiSpecificStreamInfo = nullptr;

  // Device selection UI (numeric)
  int numDevs = Pa_GetDeviceCount();
  if (numDevs > 0) {
    std::printf("Available devices:\n");
    for (int i = 0; i < numDevs; ++i) {
      const PaDeviceInfo* di = Pa_GetDeviceInfo(i);
      const PaHostApiInfo* hi = Pa_GetHostApiInfo(di->hostApi);
      std::printf("  %2d: %s (%s) [in=%d out=%d]%s%s\n", i, di->name, hi->name, di->maxInputChannels, di->maxOutputChannels,
        (i == Pa_GetDefaultInputDevice() ? " *in" : ""), (i == Pa_GetDefaultOutputDevice() ? " *out" : ""));
    }
    std::printf("Select input device index (Enter=default %d): ", Pa_GetDefaultInputDevice()); std::fflush(stdout);
    char buf[32]; if (fgets(buf, sizeof(buf), stdin)) { int sel=-1; if (sscanf(buf, "%d", &sel)==1 && sel>=0 && sel<numDevs) inParams.device = sel; }
    std::printf("Select output device index (Enter=default %d): ", Pa_GetDefaultOutputDevice()); std::fflush(stdout);
    if (fgets(buf, sizeof(buf), stdin)) { int sel=-1; if (sscanf(buf, "%d", &sel)==1 && sel>=0 && sel<numDevs) outParams.device = sel; }
    std::printf("Using in=%d out=%d\n", inParams.device, outParams.device);
  }

  err = Pa_OpenStream(&stream, &inParams, &outParams, app.fs, app.frames_per_buffer, paNoFlag, pa_callback, &app);
  if (err != paNoError) { std::fprintf(stderr, "Pa_OpenStream error: %s\n", Pa_GetErrorText(err)); Pa_Terminate(); return 1; }

  // Launch analysis thread
  app.worker = std::thread(analysis_worker, &app, chunk_ms);
  // Launch stats / UI threads
  app.stats = std::thread(stats_worker, &app);
  app.ui = std::thread(ui_worker, &app);

  std::printf("Running voice changer... pitch=%.2f formant=%.2f fs=%d buffer=%d chunk=%dms cap=%dms\n",
              app.pitch_ratio.load(), app.formant_ratio.load(), app.fs, app.frames_per_buffer, chunk_ms, app.latency_cap_ms.load());

  err = Pa_StartStream(stream);
  if (err != paNoError) { std::fprintf(stderr, "Pa_StartStream error: %s\n", Pa_GetErrorText(err)); }

  // Wait until UI requests stop
  while (app.running.load()) std::this_thread::sleep_for(std::chrono::milliseconds(50));

  app.running.store(false);
  app.cv.notify_all();
  if (app.worker.joinable()) app.worker.join();
  if (app.stats.joinable()) app.stats.join();
  if (app.ui.joinable()) app.ui.join();

  Pa_StopStream(stream);
  Pa_CloseStream(stream);
  Pa_Terminate();

  // Free any remaining chunks
  {
    std::lock_guard<std::mutex> gl(app.chunks_mtx);
    while (!app.pending_chunks.empty()) {
      free_chunk(app.pending_chunks.front().data);
      app.pending_chunks.pop_front();
    }
  }

  // Write recordings if enabled
  if (!app.rec_in_buf.empty()) {
    std::vector<double>& v = app.rec_in_buf;
    wavwrite(v.data(), static_cast<int>(v.size()), app.fs, 16, "record_in.wav");
    std::printf("Saved record_in.wav (%zu samples)\n", v.size());
  }
  if (!app.rec_out_buf.empty()) {
    std::vector<double>& v = app.rec_out_buf;
    wavwrite(v.data(), static_cast<int>(v.size()), app.fs, 16, "record_out.wav");
    std::printf("Saved record_out.wav (%zu samples)\n", v.size());
  }

  DestroySynthesizer(&app.synth);
  // Final evaluation
  double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - app.start_time).count();
  double avg_rtf=0, avg_lat=0, max_lat=0, avg_back=0, max_back=0; uint64_t N=0, drops=0, overcap=0;
  {
    std::lock_guard<std::mutex> lk(app.agg_mtx);
    N = app.agg_n; avg_rtf = (N? app.agg_sum_rtf/N : 0.0); avg_lat = (N? app.agg_sum_latency/N : 0.0);
    avg_back = (N? app.agg_sum_backlog/N : 0.0); max_lat = app.agg_max_latency; max_back = app.agg_max_backlog;
  }
  drops = app.dropped_chunks.load(); overcap = app.over_cap_events.load();
  std::printf("\n=== Session Summary ===\n");
  std::printf("time=%.1fs, avgRTF=%.2fx, avgLat=%.1fms, maxLat=%.1fms, avgBacklog=%.1fms, maxBacklog=%.1fms, cap=%dms, drops=%llu, overcap=%llu\n",
              sec, avg_rtf, avg_lat, max_lat, avg_back, max_back, app.latency_cap_ms.load(), (unsigned long long)drops, (unsigned long long)overcap);
  const char* verdict;
  if (avg_rtf >= 1.1 && avg_lat <= 200.0) verdict = "安定（会話可）";
  else if (avg_rtf >= 1.0 && avg_lat <= 600.0) verdict = "遊び用途で許容";
  else verdict = "遅延大（要改善）";
  std::printf("評価: %s\n", verdict);
  if (avg_rtf < 1.05) std::printf("提案: chunk_ms を増やす/解析を軽量化し、RTF≥1.1を確保。\n");
  if (avg_lat > app.latency_cap_ms.load()) std::printf("提案: cap を下げるとドロップ増だが遅延上限を維持可能（現在 cap=%dms, drops=%llu）。\n",
                                                     app.latency_cap_ms.load(), (unsigned long long)drops);
  if (max_back > 500.0) std::printf("提案: frame_period を長めに/fft_size を小さくして解析負荷を下げる。\n");
  return 0;
}
