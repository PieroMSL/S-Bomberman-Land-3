// Integration of KillzoneRecomp kzspu2 (GPL-3.0+); see vendor/audio/sources.json.
#include "vendor/audio/kzspu2/include/kzspu2.h"
#include "ps2x/iop/iop_host_spu2.h"
#include "raylib.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <iostream>
#include <cstdlib>
#include <vector>

namespace {
AudioStream stream{};

// ---- host audio pacing ---------------------------------------------------------------------------------------------
// kzspu2 mixes 48 kHz in guest time (one frame per 768 IOP cycles) on the EE/IOP thread; raylib's miniaudio thread
// drains the ring in real time through samples(). The Pacer sits on the drain side:
//  (1) latency cap: above BL3_AUDIO_MAX_MS the oldest excess frames are skipped (with a short cross-fade);
//  (2) rate control: playback rate follows ring fill by at most +-BL3_AUDIO_RATE_PCT (linear interpolation);
//  (3) when the guest is persistently slower than real time (> BL3_AUDIO_SLOW_PCT), WSOLA time-stretch keeps the pitch
//      and replaces most of the silence padding.
// BL3_AUDIO_LEGACY=1 restores the plain copy + silence padding. BL3_AUDIO_STATS=1 logs "[spu2-pace]" once per guest second.
struct PaceConfig {
    bool legacy = false;
    bool stretch = true;            // BL3_AUDIO_STRETCH=0 disables (3)
    bool stats = false;
    double targetFrames = 48.0 * 50; // BL3_AUDIO_TARGET_MS (default 50)
    double capFrames = 48.0 * 80;    // BL3_AUDIO_MAX_MS (default 80)
    double maxRateAdjust = 0.015;    // BL3_AUDIO_RATE_PCT (default 1.5)
    double slowThreshold = 0.05;     // BL3_AUDIO_SLOW_PCT (default 5)
    double maxStretch = 2.0;         // BL3_AUDIO_MAX_STRETCH (default 2.0)
};
PaceConfig paceConfig;

struct PaceStats {
    std::atomic<float> fillMs{0.0f};
    std::atomic<float> speed{1.0f};     // guest audio production / real time
    std::atomic<float> rate{1.0f};      // input frames consumed per output frame
    std::atomic<bool> stretching{false};
    std::atomic<uint64_t> droppedFrames{0};
    std::atomic<uint64_t> paddedFrames{0};
    std::atomic<uint32_t> capDrops{0};
    std::atomic<uint32_t> underruns{0};
    std::atomic<uint32_t> stretchEntries{0};
};
PaceStats paceStats;

bool envFlag(const char* name, bool fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    return *v != '0';
}
double envNumber(const char* name, double fallback, double lo, double hi) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    char* end = nullptr;
    const double x = std::strtod(v, &end);
    return end == v ? fallback : std::clamp(x, lo, hi);
}
void loadPaceConfig() {
    PaceConfig c;
    c.legacy = envFlag("BL3_AUDIO_LEGACY", false);
    c.stretch = envFlag("BL3_AUDIO_STRETCH", true);
    c.stats = envFlag("BL3_AUDIO_STATS", false);
    c.targetFrames = 48.0 * envNumber("BL3_AUDIO_TARGET_MS", 50.0, 20.0, 300.0);
    c.capFrames = std::max(c.targetFrames + 48.0 * 10.0, 48.0 * envNumber("BL3_AUDIO_MAX_MS", 80.0, 30.0, 340.0));
    c.maxRateAdjust = envNumber("BL3_AUDIO_RATE_PCT", 1.5, 0.0, 5.0) / 100.0;
    c.slowThreshold = envNumber("BL3_AUDIO_SLOW_PCT", 5.0, 1.0, 50.0) / 100.0;
    c.maxStretch = envNumber("BL3_AUDIO_MAX_STRETCH", 2.0, 1.0, 3.0);
    paceConfig = c;
}

class Pacer {
public:
    void init() {
        in_.reserve(65536 * 2);
        for (int64_t i = 0; i < kHop; ++i) {
            const double s = std::sin(3.14159265358979323846 * (i + 0.5) / (2.0 * kHop));
            win_[i] = static_cast<float>(s * s); // rising half of a Hann window; win_ + (1 - win_) == 1
        }
    }
    void render(int16_t* out, uint32_t frames);

private:
    static constexpr int64_t kHop = 480;      // WSOLA hop = half window: 10 ms
    static constexpr int64_t kTol = 240;      // WSOLA search radius: 5 ms
    static constexpr uint32_t kFade = 128;    // cross-fade of cap drops, fade-in after underruns (2.7 ms)
    static constexpr int64_t kCompact = 8192; // erase consumed input once this many frames are behind

    std::vector<float> in_;     // pulled input, interleaved L/R, normalised floats
    double rpos_ = 0.0;         // resampler read position (frames into in_)
    bool wsola_ = false;        // stretch mode active
    int64_t prev_ = 0;          // WSOLA: start of the previous analysis frame
    double nom_ = 0.0;          // WSOLA: nominal (tempo-scaled) position of the previous frame
    float seg_[kHop * 2] = {};  // WSOLA: last synthesised hop
    int64_t segLen_ = 0, segPos_ = 0;
    float win_[kHop] = {};
    double ratio_ = 1.0, tempo_ = 1.0, speed_ = 1.0, fillEma_ = -1.0;
    bool wantStretch_ = false, priming_ = true;
    int slowWindows_ = 0;
    uint32_t fadeIn_ = 0;
    uint64_t pulled_ = 0;       // frames removed from the ring during this callback (read + skipped)
    int64_t producedAcc_ = 0, wallAcc_ = 0;
    uint32_t lastAvailEnd_ = 0;
    bool measuring_ = false;

    int64_t inFrames() const { return static_cast<int64_t>(in_.size() / 2); }
    double bufferedFrames() const {
        const int64_t readPos = wsola_ ? prev_ + kHop : static_cast<int64_t>(rpos_);
        return static_cast<double>(std::max<int64_t>(0, inFrames() - readPos)) + (wsola_ ? double(segLen_ - segPos_) : 0.0);
    }
    uint32_t pull(int64_t frames) {
        int16_t tmp[1024 * 2];
        uint32_t got = 0;
        while (frames > 0) {
            const uint32_t want = static_cast<uint32_t>(std::min<int64_t>(frames, 1024));
            const uint32_t c = kzspu2ReadSamples(tmp, want);
            for (uint32_t i = 0; i < c * 2; ++i) in_.push_back(tmp[i] * (1.0f / 32768.0f));
            got += c; pulled_ += c; frames -= c;
            if (c < want) break;
        }
        return got;
    }
    bool ensure(int64_t endFrame) {
        if (inFrames() < endFrame) pull(endFrame - inFrames());
        return inFrames() >= endFrame;
    }
    void dropExcess(uint32_t excess); // caller guarantees ring holds >= excess + kFade and excess >= 2 * kFade
    void compact();
    int64_t search(int64_t lo, int64_t hi, int64_t natural) const;
    bool wsolaHop();
    void control(uint32_t frames);
    void measure(uint32_t frames);
};

void Pacer::dropExcess(uint32_t excess) {
    int16_t oldF[kFade * 2], newF[kFade * 2];
    if (kzspu2ReadSamples(oldF, kFade) != kFade) return;
    const uint32_t skipped = kzspu2SkipFrames(excess - kFade);
    const uint32_t got = kzspu2ReadSamples(newF, kFade);
    for (uint32_t i = 0; i < kFade; ++i) {
        const float t = got == kFade ? (i + 0.5f) / kFade : 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            in_.push_back(((1.0f - t) * oldF[i * 2 + ch] + t * (got == kFade ? newF[i * 2 + ch] : 0)) * (1.0f / 32768.0f));
    }
    pulled_ += kFade + skipped + got;
    paceStats.droppedFrames.fetch_add(skipped + got, std::memory_order_relaxed);
    paceStats.capDrops.fetch_add(1, std::memory_order_relaxed);
}

void Pacer::compact() {
    const int64_t low = wsola_ ? std::min(prev_ + kHop, static_cast<int64_t>(std::floor(nom_)) - kTol)
                               : static_cast<int64_t>(rpos_) - (kHop + kTol); // keep history for WSOLA entry
    if (low < kCompact) return;
    in_.erase(in_.begin(), in_.begin() + low * 2);
    rpos_ -= static_cast<double>(low); prev_ -= low; nom_ -= static_cast<double>(low);
}

// Candidate start in [lo, hi] whose first half best matches the natural continuation of the previous frame.
int64_t Pacer::search(int64_t lo, int64_t hi, int64_t natural) const {
    const float* ref = &in_[natural * 2];
    auto score = [&](int64_t p) {
        const float* c = &in_[p * 2];
        double xy = 0.0, yy = 1e-9;
        for (int64_t i = 0; i < kHop; i += 2) {
            const double x = ref[i * 2] + ref[i * 2 + 1], y = c[i * 2] + c[i * 2 + 1];
            xy += x * y; yy += y * y;
        }
        return xy / std::sqrt(yy);
    };
    int64_t best = lo;
    double bestScore = -1e300;
    if (natural >= lo && natural <= hi) { best = natural; bestScore = score(natural); }
    for (int64_t p = lo; p <= hi; p += 4) {
        const double s = score(p);
        if (s > bestScore) { bestScore = s; best = p; }
    }
    const int64_t coarse = best;
    for (int64_t p = std::max(lo, coarse - 3); p <= std::min(hi, coarse + 3); ++p) {
        const double s = score(p);
        if (s > bestScore) { bestScore = s; best = p; }
    }
    return best;
}

// Synthesise one hop: (1 - w) * natural continuation of the previous frame + w * best-matching new frame.
bool Pacer::wsolaHop() {
    const double nomNext = nom_ + static_cast<double>(kHop) * tempo_;
    const int64_t centre = static_cast<int64_t>(std::llround(nomNext));
    const int64_t natural = prev_ + kHop;
    const int64_t lo = std::max<int64_t>(0, centre - kTol);
    const int64_t hi = std::max(lo, centre + kTol);
    if (!ensure(std::max(hi, natural) + kHop)) return false;
    const int64_t best = search(lo, hi, natural);
    const float* a = &in_[natural * 2];
    const float* b = &in_[best * 2];
    for (int64_t i = 0; i < kHop; ++i) {
        const float w = win_[i];
        seg_[i * 2 + 0] = a[i * 2 + 0] + (b[i * 2 + 0] - a[i * 2 + 0]) * w;
        seg_[i * 2 + 1] = a[i * 2 + 1] + (b[i * 2 + 1] - a[i * 2 + 1]) * w;
    }
    prev_ = best; nom_ = nomNext; segLen_ = kHop; segPos_ = 0;
    return true;
}

void Pacer::control(uint32_t frames) {
    const PaceConfig& c = paceConfig;
    const uint32_t avail = kzspu2AvailableFrames();
    double fill = avail + bufferedFrames();
    // (1) latency cap: skip the oldest ring frames down to the middle of [target, cap].
    const double after = fill - frames;
    if (after > c.capFrames && avail > 3 * kFade) {
        const double goal = 0.5 * (c.capFrames + c.targetFrames);
        const uint32_t excess = static_cast<uint32_t>(std::min<double>(after - goal, avail - kFade));
        if (excess >= 2 * kFade) {
            dropExcess(excess);
            fill -= excess;
            fillEma_ = fill;
        }
    }
    // (2) rate control from the smoothed fill level.
    fillEma_ = fillEma_ < 0.0 ? fill : fillEma_ + 0.1 * (fill - fillEma_);
    const double err = std::clamp((fillEma_ - c.targetFrames) / c.targetFrames, -1.0, 1.0);
    ratio_ = 1.0 + c.maxRateAdjust * err;
    // (3) stretch tempo: measured guest speed, corrected by up to 10 % towards the target fill.
    tempo_ = std::clamp(speed_ * (1.0 + 0.10 * err), 1.0 / c.maxStretch, 1.0 + c.maxRateAdjust);
    paceStats.fillMs.store(static_cast<float>(fill / 48.0), std::memory_order_relaxed);
}

// Guest production rate, measured on the consumer side: frames that entered the ring per real-time frame requested.
void Pacer::measure(uint32_t frames) {
    const PaceConfig& c = paceConfig;
    const uint32_t availEnd = kzspu2AvailableFrames();
    if (measuring_) {
        producedAcc_ += static_cast<int64_t>(availEnd) - static_cast<int64_t>(lastAvailEnd_) + static_cast<int64_t>(pulled_);
        wallAcc_ += frames;
    }
    measuring_ = true;
    lastAvailEnd_ = availEnd;
    pulled_ = 0;
    if (wallAcc_ >= 12000) { // 250 ms windows
        const double inst = static_cast<double>(std::max<int64_t>(0, producedAcc_)) / static_cast<double>(wallAcc_);
        speed_ += 0.5 * (inst - speed_);
        producedAcc_ = wallAcc_ = 0;
        if (c.stretch && speed_ < 1.0 - c.slowThreshold) {
            if (++slowWindows_ >= 4) wantStretch_ = true; // ~1 s persistently slow
        } else if (speed_ > 1.0 - 0.5 * c.slowThreshold || !c.stretch) {
            slowWindows_ = 0;
            wantStretch_ = false;
        }
    }
    paceStats.speed.store(static_cast<float>(speed_), std::memory_order_relaxed);
    paceStats.rate.store(static_cast<float>(wsola_ ? tempo_ : ratio_), std::memory_order_relaxed);
    paceStats.stretching.store(wsola_, std::memory_order_relaxed);
}

void Pacer::render(int16_t* out, uint32_t frames) {
    control(frames);
    uint32_t written = 0;
    bool underrun = false;
    if (priming_) {
        const double prime = std::max(0.5 * paceConfig.targetFrames, 3.0 * kHop);
        if (kzspu2AvailableFrames() + bufferedFrames() >= prime) { priming_ = false; fadeIn_ = kFade; }
    }
    if (!priming_) {
        if (!wsola_) ensure(static_cast<int64_t>(rpos_ + frames * ratio_) + 2); // one bulk pull for the resampler
        while (written < frames) {
            float l, r;
            if (wsola_) {
                if (segPos_ == segLen_) {
                    if (!wantStretch_) { // leave at a hop boundary: the natural continuation is exact passthrough
                        wsola_ = false; rpos_ = static_cast<double>(prev_ + kHop); segLen_ = segPos_ = 0;
                        continue;
                    }
                    if (!wsolaHop()) { underrun = true; break; }
                }
                l = seg_[segPos_ * 2]; r = seg_[segPos_ * 2 + 1]; ++segPos_;
            } else {
                if (wantStretch_) { // enter: a virtual previous frame ends exactly at the read position
                    prev_ = static_cast<int64_t>(std::llround(rpos_)) - kHop;
                    nom_ = static_cast<double>(prev_);
                    wsola_ = true; segLen_ = segPos_ = 0;
                    paceStats.stretchEntries.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                const int64_t i0 = static_cast<int64_t>(rpos_);
                if (i0 + 1 >= inFrames() && !ensure(i0 + 2)) { underrun = true; break; }
                const float f = static_cast<float>(rpos_ - static_cast<double>(i0));
                const float* p = &in_[i0 * 2];
                l = p[0] + (p[2] - p[0]) * f;
                r = p[1] + (p[3] - p[1]) * f;
                rpos_ += ratio_;
            }
            if (fadeIn_) { const float g = 1.0f - static_cast<float>(fadeIn_) / kFade; --fadeIn_; l *= g; r *= g; }
            out[written * 2 + 0] = static_cast<int16_t>(std::clamp(std::lrint(l * 32768.0f), -32768L, 32767L));
            out[written * 2 + 1] = static_cast<int16_t>(std::clamp(std::lrint(r * 32768.0f), -32768L, 32767L));
            ++written;
        }
    }
    if (written < frames) {
        std::memset(out + written * 2u, 0, (frames - written) * 4u);
        paceStats.paddedFrames.fetch_add(frames - written, std::memory_order_relaxed);
    }
    if (underrun) { // wait for a cushion again instead of stuttering on every block
        priming_ = true;
        paceStats.underruns.fetch_add(1, std::memory_order_relaxed);
    }
    compact();
    measure(frames);
}

Pacer pacer;

void printPaceStats(const char* prefix) {
    std::cerr << prefix << " fill-ms=" << paceStats.fillMs.load() << " speed=" << paceStats.speed.load()
              << " rate=" << paceStats.rate.load() << " stretch=" << paceStats.stretching.load()
              << " stretch-entries=" << paceStats.stretchEntries.load() << " cap-drops=" << paceStats.capDrops.load()
              << " dropped=" << paceStats.droppedFrames.load() << " underruns=" << paceStats.underruns.load()
              << " padded=" << paceStats.paddedFrames.load() << '\n';
}

void advance(uint64_t cycle) {
    kzspu2Advance(cycle);
    static uint64_t next = 36864000;
    if (([] { static const char *cached = std::getenv("BL3_RPC_AUDIT"); return cached; }()) && cycle >= next) {
        next = cycle + 36864000;
        const auto s = kzspu2GetStatus(false);
        std::cerr << "[spu2] cycle=" << cycle << " irq=" << s.irqCount
                  << " dma=" << s.dmaCount[0] << ',' << s.dmaCount[1]
                  << " frames=" << s.framesMixed << " output-overrun=" << s.framesDropped << '\n';
    }
    static uint64_t nextPace = 36864000;
    if (paceConfig.stats && !paceConfig.legacy && cycle >= nextPace) {
        nextPace = cycle + 36864000;
        printPaceStats("[spu2-pace]");
    }
}
void samples(void* output, unsigned frames) {
    auto* pcm = static_cast<int16_t*>(output);
    if (!paceConfig.legacy) { pacer.render(pcm, frames); return; }
    const auto copied = kzspu2ReadSamples(pcm, frames);
    std::memset(pcm + copied * 2u, 0, (frames - copied) * 4u);
}
void dma(int core, uint16_t* ram, uint32_t madr, uint32_t halfwords, bool write, uint64_t cycle) {
    if (write) kzspu2DmaWrite(core, ram, halfwords, madr, cycle);
    else kzspu2DmaRead(core, ram, halfwords, madr, cycle);
}
}
void initializeOriginalSpu2() {
    loadPaceConfig();
    pacer.init();
    KzSpu2Config config{};
    config.irq = [](void*) { ps2x::iop::iopSpu2RaiseIrq(); };
    config.dmaComplete = [](void*, int core) { ps2x::iop::iopSpu2DmaComplete(core); };
    if (!kzspu2Init(config)) throw std::runtime_error("SPU2 initialization failed");
    ps2x::iop::IopHostSpu2 hooks{};
    hooks.read16 = kzspu2Read16; hooks.write16 = kzspu2Write16;
    hooks.dmaStart = dma; hooks.dmaMadr = kzspu2DmaMadr;
    hooks.advance = advance; hooks.nextEvent = kzspu2NextEventCycle;
    ps2x::iop::iopSetHostSpu2(hooks);
    if (!IsAudioDeviceReady()) throw std::runtime_error("Audio device needed for SPU2 stream");
    stream = LoadAudioStream(48000, 16, 2);
    SetAudioStreamCallback(stream, samples);
    PlayAudioStream(stream);
    std::cerr << "[spu2-pace] mode=" << (paceConfig.legacy ? "legacy" : "paced")
              << " target-ms=" << paceConfig.targetFrames / 48.0 << " max-ms=" << paceConfig.capFrames / 48.0
              << " rate-pct=" << paceConfig.maxRateAdjust * 100.0 << " stretch=" << paceConfig.stretch << '\n';
}
void shutdownOriginalSpu2() {
    StopAudioStream(stream); UnloadAudioStream(stream);
    const auto s = kzspu2GetStatus(false);
    std::cerr << "[spu2] frames=" << s.framesMixed << " irq=" << s.irqCount
              << " dma=" << s.dmaCount[0] << ',' << s.dmaCount[1]
              << " output-overrun=" << s.framesDropped << '\n';
    if (!paceConfig.legacy) printPaceStats("[spu2-pace] final");
    ps2x::iop::iopSetHostSpu2({});
    kzspu2Shutdown();
}
