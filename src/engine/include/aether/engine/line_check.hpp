// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loudspeaker line check: one generator is routed to each output channel in turn, for a fixed time per channel,
// so the engineer can walk the system and hear (or measure) every line on its own.
// Safety: it uses the generator's own level (subject to the safety limit) and fade-in; anything that stops the
// generator (emergency stop, device lost, the user) aborts the check; it always ends with the generator off and
// its original routing restored.
#pragma once

#include "aether/engine/audio_engine.hpp"

#include <chrono>
#include <string>
#include <vector>

namespace aether::engine {

class LineCheck {
public:
    struct State {
        bool running = false;
        int step = 0;          // 0-based index into channels
        int steps = 0;
        int channel = -1;      // output channel playing now (0-based)
        double remainingSeconds = 0.0;  // in this step
        std::string message;   // why it ended, when it did
    };

    explicit LineCheck(AudioEngine& engine) : engine_(engine) {}
    ~LineCheck() { stop("line check closed"); }
    LineCheck(const LineCheck&) = delete;
    LineCheck& operator=(const LineCheck&) = delete;

    // Starts on `generatorId` (which must have an output device) with the given output channels.
    bool start(int generatorId, std::vector<int> channels, double secondsPerChannel, std::string* error = nullptr);
    // Advances when a step's time is up; call a few times a second.
    void tick();
    // Ends now: generator off, routing restored.
    void stop(const std::string& why = "stopped");
    [[nodiscard]] State state() const;
    [[nodiscard]] bool running() const { return running_; }
    // The generator's settings before the check (what a session should store while it runs).
    [[nodiscard]] const GeneratorSettings& original() const { return saved_; }

private:
    void route(int channel);
    void finish(const std::string& why);

    using Clock = std::chrono::steady_clock;
    AudioEngine& engine_;
    int generator_ = -1;
    std::vector<int> channels_;
    double seconds_ = 3.0;
    std::size_t step_ = 0;
    Clock::time_point stepStart_{};
    GeneratorSettings saved_;
    bool running_ = false;
    std::string message_;
};

}  // namespace aether::engine
