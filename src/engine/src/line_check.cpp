// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/engine/line_check.hpp"

#include <algorithm>
#include <format>

namespace aether::engine {

bool LineCheck::start(int generatorId, std::vector<int> channels, double secondsPerChannel, std::string* error) {
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        return false;
    };
    if (running_) return fail("a line check is already running");
    if (channels.empty()) return fail("choose at least one output channel");
    if (!(secondsPerChannel >= 0.5)) return fail("allow at least 0.5 s per channel");
    const auto settings = engine_.generatorSettings(generatorId);
    if (!settings) return fail("unknown generator");
    if (settings->outputDeviceId.empty()) return fail("choose the generator's output device first");
    saved_ = *settings;
    generator_ = generatorId;
    channels_ = std::move(channels);
    seconds_ = secondsPerChannel;
    step_ = 0;
    message_.clear();
    running_ = true;
    route(channels_.front());
    std::string e;
    if (!engine_.generatorStatus(generatorId).enabled && !engine_.enableGenerator(generatorId, &e)) {
        finish("could not start: " + e);
        return fail(e);
    }
    stepStart_ = Clock::now();
    return true;
}

void LineCheck::route(int channel) {
    GeneratorSettings s = saved_;
    s.routes = {{channel, 0.0, true}};
    for (const auto& r : saved_.routes)  // keep that channel's trim if it had one
        if (r.channel == channel) s.routes.front().trimDb = r.trimDb;
    std::string e;
    engine_.updateGenerator(generator_, s, &e);
}

void LineCheck::tick() {
    if (!running_) return;
    if (!engine_.generatorStatus(generator_).enabled) {  // emergency stop, device lost, or switched off by hand
        finish(engine_.emergencyStopped() ? "aborted: emergency stop" : "aborted: the generator was switched off");
        return;
    }
    if (std::chrono::duration<double>(Clock::now() - stepStart_).count() < seconds_) return;
    if (++step_ >= channels_.size()) {
        finish(std::format("done: {} channel(s) checked", channels_.size()));
        return;
    }
    route(channels_[step_]);
    stepStart_ = Clock::now();
}

void LineCheck::stop(const std::string& why) {
    if (running_) finish(why);
}

void LineCheck::finish(const std::string& why) {
    running_ = false;
    message_ = why;
    engine_.disableGenerator(generator_);
    std::string e;
    engine_.updateGenerator(generator_, saved_, &e);  // original routing (the generator stays off)
}

LineCheck::State LineCheck::state() const {
    State s;
    s.running = running_;
    s.steps = static_cast<int>(channels_.size());
    s.step = static_cast<int>(std::min(step_, channels_.empty() ? std::size_t{0} : channels_.size() - 1));
    s.channel = running_ && step_ < channels_.size() ? channels_[step_] : -1;
    s.remainingSeconds = running_ ? std::max(0.0, seconds_ - std::chrono::duration<double>(Clock::now() - stepStart_).count()) : 0.0;
    s.message = message_;
    return s;
}

}  // namespace aether::engine
