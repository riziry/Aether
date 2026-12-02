// SPDX-License-Identifier: GPL-3.0-or-later
// JSON (de)serialisation of engine and session types.
#pragma once

#include "aether/data/model.hpp"

#include <nlohmann/json.hpp>

namespace aether::data {

nlohmann::json toJson(const engine::SpectrumConfig& c);
nlohmann::json toJson(const engine::TransferConfig& c);
nlohmann::json toJson(const engine::SplMeterConfig& c);
nlohmann::json toJson(const engine::GeneratorSettings& g);
nlohmann::json toJson(const engine::Calibration& c);
nlohmann::json toJson(const audio::StreamConfig& c);
nlohmann::json toJson(const dsp::SignalSpec& s);
nlohmann::json toJson(const Trace& t, bool includeIr);
nlohmann::json toJson(const TargetCurve& t);
nlohmann::json toJson(const SessionDocument& s);

// Channel ids are runtime values; configurations reference channels by key and are resolved on load.
void fromJson(const nlohmann::json& j, engine::SpectrumConfig& c);
void fromJson(const nlohmann::json& j, engine::TransferConfig& c);
void fromJson(const nlohmann::json& j, engine::SplMeterConfig& c);
void fromJson(const nlohmann::json& j, engine::GeneratorSettings& g);
void fromJson(const nlohmann::json& j, engine::Calibration& c);
void fromJson(const nlohmann::json& j, audio::StreamConfig& c);
void fromJson(const nlohmann::json& j, dsp::SignalSpec& s);
void fromJson(const nlohmann::json& j, Trace& t);
void fromJson(const nlohmann::json& j, TargetCurve& t);
void fromJson(const nlohmann::json& j, SessionDocument& s);

}  // namespace aether::data
