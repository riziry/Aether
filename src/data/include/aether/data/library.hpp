// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/engine/channels.hpp"
#include "aether/engine/engines.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct sqlite3;

namespace aether::data {

struct LibraryItem {
    std::int64_t id = 0;
    std::string kind;  // "session", "trace", "target", "impulse", "report"
    std::string name;
    std::string path;
    std::string createdUtc, modifiedUtc;
    std::string tags;
    std::string notes;
    double sampleRate = 0.0;
};

struct CalibrationRecord {
    std::int64_t id = 0;
    std::string channelKey;
    engine::Calibration calibration;
    double verificationDeviationDb = 0.0;  // NaN when the record is a calibration, value when a verification
    bool isVerification = false;
};

struct SplLogInfo {
    std::int64_t id = 0;
    std::string name;
    std::string startedUtc, stoppedUtc;
    double intervalSeconds = 1.0;
    std::string channel;
    bool calibrated = false;
    double calibrationOffsetDb = 0.0;
    double compensationDb = 0.0;
    std::string compensationNote;
    std::vector<double> octaveCenters;
    std::string notes;
    std::string genesisHash;
};

struct SplLogEntry {
    std::int64_t seq = 0;
    std::string timeUtc;
    std::string type;  // "record", "note", "alarm", "warning", "start", "stop"
    double seconds = 0.0;
    double laeq = 0, lceq = 0, lzeq = 0, lafMax = 0, lasMax = 0, lafMin = 0, lapk = 0, lcpk = 0, lzpk = 0;
    std::vector<double> octaveLeq;
    std::string text;
    double level = 0.0;
    std::string hash;
};

struct SplIntegrityReport {
    bool ok = false;
    std::size_t entries = 0;
    std::int64_t firstBadSeq = -1;
    std::string message;
};

class DataLibrary {
public:
    explicit DataLibrary(const std::filesystem::path& dbFile);
    ~DataLibrary();
    DataLibrary(const DataLibrary&) = delete;
    DataLibrary& operator=(const DataLibrary&) = delete;

    [[nodiscard]] bool ok() const { return db_ != nullptr; }
    [[nodiscard]] std::string lastError() const;

    std::int64_t upsertItem(const LibraryItem& item);  // by path when id == 0
    [[nodiscard]] std::vector<LibraryItem> search(const std::string& text, const std::string& kind = {}) const;
    bool removeItem(std::int64_t id);

    std::int64_t addCalibration(const std::string& channelKey, const engine::Calibration& c);
    std::int64_t addVerification(const std::string& channelKey, const engine::Calibration& c, double deviationDb);
    [[nodiscard]] std::vector<CalibrationRecord> calibrationHistory(const std::string& channelKey = {}) const;

    std::int64_t createSplLog(SplLogInfo info);
    bool appendSplRecord(std::int64_t logId, const engine::SplIntervalRecord& r, const std::string& timeUtc);
    bool appendSplEvent(std::int64_t logId, const std::string& type, const std::string& text, double level, const std::string& timeUtc);
    bool closeSplLog(std::int64_t logId, const std::string& timeUtc);
    [[nodiscard]] std::vector<SplLogInfo> splLogs() const;
    [[nodiscard]] std::optional<SplLogInfo> splLog(std::int64_t id) const;
    [[nodiscard]] std::vector<SplLogEntry> splEntries(std::int64_t logId, std::int64_t afterSeq = -1, std::size_t limit = 1000000) const;
    [[nodiscard]] SplIntegrityReport verifySplLog(std::int64_t logId) const;
    bool exportSplLogCsv(std::int64_t logId, const std::filesystem::path& path, std::string* error = nullptr) const;
    bool exportSplLogJson(std::int64_t logId, const std::filesystem::path& path, std::string* error = nullptr) const;

    // Canonical text hashed for an entry (exposed for tests and external verification tools).
    [[nodiscard]] static std::string canonical(const SplLogEntry& e);

private:
    bool appendEntry(std::int64_t logId, SplLogEntry e);
    void exec(const char* sql);
    sqlite3* db_ = nullptr;
    mutable std::mutex mutex_;
    mutable std::string error_;
};

// Asynchronous SPL logging: records from the analysis thread are queued and written by a worker thread.
class SplLogger {
public:
    explicit SplLogger(DataLibrary& lib);
    ~SplLogger();
    std::int64_t start(SplLogInfo info);
    void stop(std::int64_t logId);
    void push(std::int64_t logId, const engine::SplIntervalRecord& r);
    void event(std::int64_t logId, std::string type, std::string text, double level = 0.0);
    void flush();

private:
    struct Item {
        std::int64_t log = 0;
        bool isRecord = true;
        engine::SplIntervalRecord record;
        std::string type, text;
        double level = 0.0;
        std::string time;
        bool close = false;
    };
    void run();
    DataLibrary& lib_;
    std::mutex mutex_;
    std::condition_variable cv_, idle_;
    std::deque<Item> queue_;
    bool stop_ = false, busy_ = false;
    std::thread thread_;
};

}  // namespace aether::data
