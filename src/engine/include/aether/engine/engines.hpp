// SPDX-License-Identifier: GPL-3.0-or-later
//
// Measurement engines. Every engine runs on the analysis thread (process()) and publishes immutable
// results; configuration setters may be called from any thread and take effect on the next cycle.
#pragma once

#include "aether/dsp/averaging.hpp"
#include "aether/dsp/delay.hpp"
#include "aether/dsp/octave.hpp"
#include "aether/dsp/spectrum.hpp"
#include "aether/dsp/spl.hpp"
#include "aether/dsp/transfer.hpp"
#include "aether/dsp/weighting.hpp"
#include "aether/dsp/window.hpp"
#include "aether/engine/channels.hpp"
#include "aether/engine/result_slot.hpp"

#include <atomic>
#include <complex>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace aether::engine {

enum class EngineKind { Spectrum, Transfer, Spl, LiveAverage };
[[nodiscard]] std::string_view engineKindName(EngineKind k);

// Read access to channel histories for the analysis thread.
class ProcessContext {
public:
    virtual ~ProcessContext() = default;
    [[nodiscard]] virtual double sampleRate() const = 0;
    [[nodiscard]] virtual const ChannelHistory* history(ChannelId id) const = 0;
    [[nodiscard]] virtual const ChannelInfo* info(ChannelId id) const = 0;
    // Maps an absolute sample index on channel `from`'s device timeline to channel `to`'s timeline
    // (identity for channels of the same device; system-clock anchored otherwise).
    [[nodiscard]] virtual std::int64_t mapIndex(ChannelId from, std::int64_t index, ChannelId to) const = 0;
    [[nodiscard]] virtual double timeSeconds() const = 0;  // monotonic engine time
    // True when both channels are sampled by the same device clock (same timeline). Channels of different
    // devices, or a generator's internal reference and an input, can drift against each other.
    [[nodiscard]] virtual bool sameClock(ChannelId, ChannelId) const { return true; }
};

class MeasurementEngine {
public:
    MeasurementEngine(EngineKind kind, int id, std::string name);
    virtual ~MeasurementEngine() = default;
    MeasurementEngine(const MeasurementEngine&) = delete;
    MeasurementEngine& operator=(const MeasurementEngine&) = delete;

    [[nodiscard]] int id() const noexcept { return id_; }
    [[nodiscard]] EngineKind kind() const noexcept { return kind_; }
    [[nodiscard]] std::string name() const;
    void setName(std::string n);
    [[nodiscard]] bool active() const noexcept { return active_.load(); }
    // Paused engines keep their last result and stop consuming input.
    void setActive(bool a) noexcept { active_.store(a); }
    void requestReset() noexcept { resetRequested_.store(true); }

    virtual void process(const ProcessContext& ctx) = 0;  // analysis thread only

protected:
    bool takeReset() noexcept { return resetRequested_.exchange(false); }

private:
    EngineKind kind_;
    int id_;
    mutable std::mutex nameMutex_;
    std::string name_;
    std::atomic<bool> active_{true};
    std::atomic<bool> resetRequested_{false};
};

// ------------------------------------------------------------------------------------------------
// Real-time spectrum analyser
// ------------------------------------------------------------------------------------------------
struct SpectrumConfig {
    ChannelId channel = kNoChannel;
    std::size_t fftSize = 16384;
    dsp::WindowType window = dsp::WindowType::Hann;
    double overlap = 0.5;                         // 0 .. 0.875
    dsp::AverageMode averaging = dsp::AverageMode::Exponential;
    std::size_t averageFrames = 8;                // FIFO length
    double averageSeconds = 1.0;                  // exponential time constant / time-based FIFO span
    bool fifoByTime = false;                      // FIFO length derived from averageSeconds
    dsp::Weighting weighting = dsp::Weighting::Z;
    bool useCustomWeighting = false;
    dsp::Curve customWeighting;                   // dB added to the spectrum (log-frequency interpolation)
    int bandFraction = 0;                         // 0 = narrow band only; 1, 3, 6, 12, 24, 48
    bool peakHold = false;
    double peakDecayDbPerSecond = 0.0;            // 0 = infinite hold
    bool harmonicAnalysis = false;
    double fundamentalHz = 0.0;                   // 0 = strongest component
    bool spectrograph = true;
    std::size_t spectrographColumns = 1024;
    double spectrographMinHz = 20.0;
    std::size_t spectrographHistory = 1500;       // rows kept
};

struct SpectrumResult {
    double sampleRate = 0.0;
    std::size_t fftSize = 0;
    ChannelId channel = kNoChannel;
    bool calibrated = false;    // levels are dB SPL (else dBFS)
    double offsetDb = 0.0;
    std::size_t frames = 0;
    std::vector<double> freq;   // bin centres 1 .. N/2
    std::vector<float> lineDb;  // tone-calibrated level per bin
    std::vector<float> peakDb;  // peak hold (empty when disabled)
    std::vector<double> bandCenters;
    std::vector<std::string> bandLabels;
    std::vector<float> bandDb;
    std::vector<std::uint8_t> bandUnderResolved;
    double levelZ = -300.0, levelA = -300.0, levelC = -300.0;  // broadband from the averaged spectrum
    double levelWeighted = -300.0;                            // with the selected weighting
    dsp::HarmonicAnalysis harmonics;
};

struct SpectrographBlock {
    std::uint64_t firstRow = 0;   // sequence number of the first returned row
    std::size_t columns = 0;
    std::vector<float> data;      // rows x columns, oldest first
    double fMin = 0.0, fMax = 0.0;
    double rowSeconds = 0.0;
    bool calibrated = false;
};

class SpectrumEngine final : public MeasurementEngine {
public:
    static constexpr double kMaxHopSeconds = 0.04;  // longest time between two spectra (see rebuild)
    SpectrumEngine(int id, std::string name, SpectrumConfig cfg);
    [[nodiscard]] SpectrumConfig config() const;
    void setConfig(const SpectrumConfig& cfg);
    void clearPeakHold() noexcept { clearPeak_.store(true); }
    [[nodiscard]] std::shared_ptr<const SpectrumResult> result() const { return slot_.get(); }
    [[nodiscard]] std::uint64_t resultSequence() const noexcept { return slot_.sequence(); }
    // Rows newer than `afterRow` (at most maxRows, the newest ones).
    [[nodiscard]] SpectrographBlock spectrograph(std::uint64_t afterRow, std::size_t maxRows) const;
    [[nodiscard]] std::uint64_t spectrographRowCount() const;
    void process(const ProcessContext& ctx) override;

private:
    void rebuild(double fs);
    void publish(const ProcessContext& ctx);

    mutable std::mutex cfgMutex_;
    SpectrumConfig pending_;
    bool dirty_ = true;
    std::atomic<bool> clearPeak_{false};

    // analysis-thread state
    SpectrumConfig cfg_;
    double fs_ = 0.0;
    std::unique_ptr<dsp::FrameSpectrum> spec_;
    dsp::SpectralAverager<double> avg_;
    std::vector<double> weight_, weightA_, weightC_, frame_, avgOut_, peak_;
    // Harmonic analysis runs on its own Blackman-Harris spectrum (sidelobes -92 dB) unless the display window is
    // already that: a Hann window's leakage around the fundamental reads as about 2 % THD+N on a clean tone.
    std::unique_ptr<dsp::FrameSpectrum> harmSpec_;
    dsp::SpectralAverager<double> harmAvg_;
    std::vector<double> harmFrame_, harmOut_;
    std::vector<float> samples_;
    std::vector<dsp::Band> bands_;
    dsp::BandAggregator agg_;
    std::size_t hop_ = 0;
    std::int64_t nextEnd_ = -1;
    double lastPublish_ = -1.0, lastFrameTime_ = -1.0, lastPeakUpdate_ = 0.0;
    bool unpublished_ = false;  // frames averaged since the last publish
    std::vector<std::pair<std::size_t, std::size_t>> colBins_;
    ResultSlot<SpectrumResult> slot_;

    mutable std::mutex sgMutex_;
    std::deque<std::vector<float>> sgRows_;
    std::uint64_t sgCount_ = 0;
    double sgFMin_ = 20.0, sgFMax_ = 20000.0, sgRowSeconds_ = 0.0;
    bool sgCalibrated_ = false;
};

// ------------------------------------------------------------------------------------------------
// Dual-channel transfer function
// ------------------------------------------------------------------------------------------------
struct TransferConfig {
    ChannelId reference = kNoChannel;
    ChannelId measurement = kNoChannel;
    bool multiTimeWindow = true;
    std::size_t fftSize = 16384;                  // fixed-size mode
    dsp::WindowType window = dsp::WindowType::Hann;
    double overlap = 0.5;
    dsp::AverageMode averaging = dsp::AverageMode::Fifo;
    std::size_t averageFrames = 8;                // in frames of the longest window
    double averageSeconds = 1.0;                  // exponential time constant
    dsp::TfAveraging averagingType = dsp::TfAveraging::Vector;
    double delayMs = 0.0;                         // reference delay compensation (may be fractional)
    double smoothingFraction = 0.0;               // b of 1/b-octave smoothing (0 = off)
    bool invertPolarity = false;
    double minFrequency = 10.0;
    // delay finder
    double delayFinderLowHz = 100.0;
    double delayFinderHighHz = 10000.0;
    double delaySearchMs = 1000.0;
    bool trackDelay = false;
    double trackIntervalSeconds = 1.0;
    bool stopTrackingWhenStable = true;
    double stableToleranceMs = 0.03;
    int stableCount = 4;
    bool applyFoundDelay = true;                  // copy found delays into delayMs
    // Signal gate: frames whose reference or measurement RMS is below this level are not averaged (a pulled
    // cable or a muted source must not corrupt the average); the result is flagged instead. -300 = off.
    double signalGateDbfs = -90.0;
    // Reference and measurement on different device clocks: estimate the drift from periodic delay probes and
    // compensate it frame by frame (integer plus fractional delay).
    bool compensateDrift = true;
    double driftProbeSeconds = 2.0;
};

struct TransferResult {
    double sampleRate = 0.0;
    std::size_t frames = 0;
    double delayMs = 0.0;
    std::vector<double> freq;
    std::vector<float> magnitudeDb, phaseDeg, coherence, groupDelayMs;
    std::vector<std::complex<float>> h;  // complex response (after smoothing / delay compensation)
    std::vector<float> irTimeMs, ir;     // live impulse response
    double referenceDbfs = -300.0, measurementDbfs = -300.0;  // broadband levels
    dsp::TransferSpectra spectra;        // raw averaged spectra (for captures and averaging)
    // Signal integrity. While a flag is set the averages are frozen at the last valid data.
    bool referenceLost = false;          // reference below the signal gate (cable pulled, source muted)
    bool measurementLost = false;        // measurement below the signal gate
    bool stale = false;                  // no new audio for more than 1 s (device lost or stalled)
    double lastFrameSeconds = -1.0;      // engine time of the newest averaged frame
    double publishedSeconds = 0.0;       // engine time of this result
    // Clock domains
    bool crossClock = false;             // reference and measurement are sampled by different clocks
    bool driftValid = false;             // a drift estimate is available (and applied when compensating)
    bool driftCompensated = false;
    double driftPpm = 0.0;               // measurement clock relative to the reference clock
    double driftOffsetMs = 0.0;          // delay accumulated by drift and added to delayMs
};

struct DelayHistoryEntry {
    double timeSeconds = 0.0;
    dsp::DelayEstimate estimate;
};

struct DelayStatus {
    bool searching = false;
    bool tracking = false;
    bool stable = false;
    std::optional<dsp::DelayEstimate> last;
    std::vector<DelayHistoryEntry> history;  // newest last (bounded)
};

class TransferEngine final : public MeasurementEngine {
public:
    TransferEngine(int id, std::string name, TransferConfig cfg);
    [[nodiscard]] TransferConfig config() const;
    void setConfig(const TransferConfig& cfg);
    void setDelayMs(double ms);
    [[nodiscard]] double delayMs() const;
    void findDelay() noexcept { findRequested_.store(true); }
    void setTracking(bool on);
    [[nodiscard]] DelayStatus delayStatus() const;
    [[nodiscard]] std::shared_ptr<const TransferResult> result() const { return slot_.get(); }
    [[nodiscard]] std::uint64_t resultSequence() const noexcept { return slot_.sequence(); }
    void process(const ProcessContext& ctx) override;

private:
    struct Window {
        dsp::TransferAccumulator acc;
        std::size_t fftSize = 0, hop = 0, kLo = 0, kHi = 0;
        std::int64_t nextEnd = -1;  // on the measurement timeline
    };
    void rebuild(double fs);
    void runDelayFinder(const ProcessContext& ctx);
    void publish(const ProcessContext& ctx);
    void updateDrift();
    [[nodiscard]] double driftSamplesAt(std::int64_t measIndex) const;

    mutable std::mutex cfgMutex_;
    TransferConfig pending_;
    bool dirty_ = true;
    bool structural_ = true;  // FFT layout or channels changed (reset accumulators)
    std::atomic<bool> findRequested_{false};

    TransferConfig cfg_;
    double fs_ = 0.0;
    std::vector<Window> windows_;
    std::vector<float> ref_, meas_;
    double lastPublish_ = -1.0, lastTrack_ = -1.0;
    double refPower_ = 0.0, measPower_ = 0.0;
    ResultSlot<TransferResult> slot_;

    // signal integrity
    bool hasData_ = false;
    double lastFrameSeen_ = -1.0, lastAccepted_ = -1.0, lastRefOk_ = -1.0, lastMeasOk_ = -1.0;
    // live impulse response is refreshed at most 5 times per second
    double lastIr_ = -1.0;
    std::vector<float> irCache_, irTimeCache_;

    // clock drift between the reference and measurement devices
    struct DriftPoint {
        std::int64_t index = 0;     // measurement index at the centre of the analysed block
        double delaySamples = 0.0;  // delay found there (raw, without drift compensation)
    };
    bool crossClock_ = false;
    std::deque<DriftPoint> driftPoints_;
    bool driftValid_ = false;
    bool resetForDrift_ = false;           // first drift estimate: frames averaged before it were smeared
    double driftSlope_ = 0.0;              // delay change in samples per measurement sample
    std::int64_t driftAnchorIndex_ = 0;    // drift offset = anchorOffset + slope * (index - anchorIndex)
    double driftAnchorOffset_ = 0.0;
    std::int64_t delaySetIndex_ = -1;      // measurement index at which the applied found delay was measured
    std::int64_t pendingAnchor_ = -1;      // re-anchor drift together with the next delayMs change
    double lastProbe_ = -1.0;
    std::int64_t pendingCentre_ = 0;       // centre index of the running delay search
    bool pendingApply_ = false;            // the running search may update delayMs (request or tracking)
    bool pendingManual_ = false;           // the running search was requested by the user
    std::deque<double> stableValues_;      // recent confident delays (or residuals after drift), samples

    mutable std::mutex delayMutex_;
    std::future<dsp::DelayEstimate> delayFuture_;
    DelayStatus delay_;
};

// ------------------------------------------------------------------------------------------------
// Sound level meter
// ------------------------------------------------------------------------------------------------
struct SplMeterConfig {
    ChannelId channel = kNoChannel;
    int leqWindowSeconds = 60;
    bool octaveBands = true;
    double compensationDb = 0.0;      // estimate of the level at another location (applied only when calibrated)
    std::string compensationNote;     // e.g. "FOH -> front row"
    double logIntervalSeconds = 1.0;  // interval statistics for logging (0 = off)
};

struct SplReadings {
    ChannelId channel = kNoChannel;
    bool calibrated = false;
    double calibrationOffsetDb = 0.0;
    double compensationDb = 0.0;  // included in all levels when calibrated
    dsp::SplLevels levels;
    // Signal integrity: levels are frozen at their last values while no audio arrives.
    bool stale = false;            // no new samples for more than 0.5 s
    bool inputConnected = true;    // the channel's device is running
    double dataAgeSeconds = 0.0;   // time since the newest processed sample
};

struct SplIntervalRecord {
    // Interval: statistics of one log interval. A partial interval was closed early because the input
    // stopped. GapStart/GapEnd bracket a period without audio (device lost or stalled); gapSeconds on
    // GapEnd is its length.
    enum class Kind { Interval, GapStart, GapEnd };
    Kind kind = Kind::Interval;
    bool partial = false;
    double gapSeconds = 0.0;
    int engineId = 0;
    ChannelId channel = kNoChannel;
    double endTimeSeconds = 0.0;  // engine time
    bool calibrated = false;
    double compensationDb = 0.0;
    dsp::SplInterval interval;
    std::vector<double> octaveCenters;
};

class SplEngine final : public MeasurementEngine {
public:
    SplEngine(int id, std::string name, SplMeterConfig cfg);
    [[nodiscard]] SplMeterConfig config() const;
    void setConfig(const SplMeterConfig& cfg);
    [[nodiscard]] std::shared_ptr<const SplReadings> readings() const { return slot_.get(); }
    [[nodiscard]] std::uint64_t readingsSequence() const noexcept { return slot_.sequence(); }
    // Called on the analysis thread for every completed log interval; keep it short (queue the record).
    void setIntervalHandler(std::function<void(const SplIntervalRecord&)> h);
    void process(const ProcessContext& ctx) override;

private:
    mutable std::mutex cfgMutex_;
    SplMeterConfig pending_;
    bool dirty_ = true;
    std::function<void(const SplIntervalRecord&)> handler_;

    SplMeterConfig cfg_;
    double fs_ = 0.0;
    double appliedOffset_ = 0.0;
    bool calibrated_ = false;
    dsp::SplMeter meter_;
    std::int64_t next_ = -1;
    std::int64_t samplesInInterval_ = 0;
    std::vector<float> buf_;
    double lastPublish_ = -1.0, intervalStart_ = -1.0;
    double lastSampleTime_ = -1.0;  // engine time when audio last arrived
    bool inGap_ = false;
    double gapStart_ = 0.0;
    ResultSlot<SplReadings> slot_;
};

// ------------------------------------------------------------------------------------------------
// Live average of several transfer-function engines (spatial averaging in real time)
// ------------------------------------------------------------------------------------------------
struct LiveAverageConfig {
    std::vector<std::shared_ptr<TransferEngine>> sources;
    dsp::TraceAverageType type = dsp::TraceAverageType::Polar;
};

class LiveAverageEngine final : public MeasurementEngine {
public:
    LiveAverageEngine(int id, std::string name, LiveAverageConfig cfg);
    void setConfig(LiveAverageConfig cfg);
    [[nodiscard]] LiveAverageConfig config() const;
    [[nodiscard]] std::shared_ptr<const TransferResult> result() const { return slot_.get(); }
    [[nodiscard]] std::uint64_t resultSequence() const noexcept { return slot_.sequence(); }
    void process(const ProcessContext& ctx) override;

private:
    mutable std::mutex mutex_;
    LiveAverageConfig cfg_;
    std::vector<std::uint64_t> seen_;
    ResultSlot<TransferResult> slot_;
};

// Averages complete transfer results (stored traces or live engines) on the first input's grid.
[[nodiscard]] TransferResult averageTransferResults(const std::vector<std::shared_ptr<const TransferResult>>& inputs,
                                                    dsp::TraceAverageType type);

}  // namespace aether::engine
