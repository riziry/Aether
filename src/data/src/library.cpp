// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/data/library.hpp"

#include "aether/data/model.hpp"
#include "aether/data/sha256.hpp"

#include <sqlite3.h>

#include <cmath>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>

namespace aether::data {

namespace {

class Stmt {
public:
    Stmt(sqlite3* db, const char* sql) { sqlite3_prepare_v2(db, sql, -1, &s_, nullptr); }
    ~Stmt() { sqlite3_finalize(s_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    explicit operator bool() const { return s_ != nullptr; }
    Stmt& bind(int i, const std::string& v) {
        sqlite3_bind_text(s_, i, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        return *this;
    }
    Stmt& bind(int i, double v) {
        sqlite3_bind_double(s_, i, v);
        return *this;
    }
    Stmt& bind(int i, std::int64_t v) {
        sqlite3_bind_int64(s_, i, v);
        return *this;
    }
    Stmt& bind(int i, int v) { return bind(i, static_cast<std::int64_t>(v)); }
    bool step() { return sqlite3_step(s_) == SQLITE_ROW; }
    bool run() {
        const int rc = sqlite3_step(s_);
        return rc == SQLITE_DONE || rc == SQLITE_ROW;
    }
    std::string text(int c) const {
        const auto* p = sqlite3_column_text(s_, c);
        return p ? reinterpret_cast<const char*>(p) : "";
    }
    double real(int c) const { return sqlite3_column_double(s_, c); }
    std::int64_t integer(int c) const { return sqlite3_column_int64(s_, c); }

private:
    sqlite3_stmt* s_ = nullptr;
};

std::string joinNumbers(const std::vector<double>& v, int precision) {
    std::string s;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) s += ';';
        s += std::format("{:.{}f}", v[i], precision);
    }
    return s;
}

std::vector<double> splitNumbers(const std::string& s) {
    std::vector<double> v;
    std::size_t pos = 0;
    while (pos < s.size()) {
        const std::size_t e = s.find(';', pos);
        v.push_back(std::strtod(s.substr(pos, e - pos).c_str(), nullptr));
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    return v;
}

double r2(double v) { return std::isfinite(v) ? std::round(v * 100.0) / 100.0 : -999.0; }

std::string genesis(const SplLogInfo& i) {
    return Sha256::hex(std::format("AETHER SPL log|{}|{}|{}|{}|{}|{:.2f}|{:.2f}|{}", i.id, i.name, i.startedUtc, i.channel,
                                   i.calibrated ? 1 : 0, i.calibrationOffsetDb, i.compensationDb, i.intervalSeconds));
}

}  // namespace

DataLibrary::DataLibrary(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (sqlite3_open_v2(file.string().c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        error_ = db_ ? sqlite3_errmsg(db_) : "cannot open database";
        sqlite3_close(db_);
        db_ = nullptr;
        return;
    }
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=NORMAL;");
    exec("CREATE TABLE IF NOT EXISTS items (id INTEGER PRIMARY KEY AUTOINCREMENT, kind TEXT, name TEXT, path TEXT UNIQUE, "
         "created TEXT, modified TEXT, tags TEXT, notes TEXT, sample_rate REAL);");
    exec("CREATE TABLE IF NOT EXISTS calibrations (id INTEGER PRIMARY KEY AUTOINCREMENT, channel_key TEXT, json TEXT, "
         "verification INTEGER, deviation_db REAL, created TEXT);");
    exec("CREATE TABLE IF NOT EXISTS spl_logs (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT, started TEXT, stopped TEXT, "
         "interval_s REAL, channel TEXT, calibrated INTEGER, offset_db REAL, compensation_db REAL, compensation_note TEXT, "
         "octave_centers TEXT, notes TEXT, genesis TEXT);");
    exec("CREATE TABLE IF NOT EXISTS spl_entries (log_id INTEGER, seq INTEGER, t TEXT, type TEXT, seconds REAL, laeq REAL, "
         "lceq REAL, lzeq REAL, lafmax REAL, lasmax REAL, lafmin REAL, lapk REAL, lcpk REAL, lzpk REAL, octaves TEXT, text TEXT, "
         "level REAL, hash TEXT, PRIMARY KEY (log_id, seq));");
}

DataLibrary::~DataLibrary() {
    if (db_) sqlite3_close(db_);
}

void DataLibrary::exec(const char* sql) {
    char* msg = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &msg) != SQLITE_OK && msg) error_ = msg;
    sqlite3_free(msg);
}

std::string DataLibrary::lastError() const {
    std::lock_guard lock(mutex_);
    return error_;
}

std::int64_t DataLibrary::upsertItem(const LibraryItem& item) {
    if (!db_) return 0;
    std::lock_guard lock(mutex_);
    Stmt s(db_,
           "INSERT INTO items (kind, name, path, created, modified, tags, notes, sample_rate) VALUES (?,?,?,?,?,?,?,?) "
           "ON CONFLICT(path) DO UPDATE SET kind=excluded.kind, name=excluded.name, modified=excluded.modified, "
           "tags=excluded.tags, notes=excluded.notes, sample_rate=excluded.sample_rate;");
    const std::string now = nowUtc();
    s.bind(1, item.kind).bind(2, item.name).bind(3, item.path).bind(4, item.createdUtc.empty() ? now : item.createdUtc);
    s.bind(5, now).bind(6, item.tags).bind(7, item.notes).bind(8, item.sampleRate);
    if (!s.run()) {
        error_ = sqlite3_errmsg(db_);
        return 0;
    }
    Stmt q(db_, "SELECT id FROM items WHERE path = ?;");
    q.bind(1, item.path);
    return q.step() ? q.integer(0) : 0;
}

std::vector<LibraryItem> DataLibrary::search(const std::string& text, const std::string& kind) const {
    std::vector<LibraryItem> r;
    if (!db_) return r;
    std::lock_guard lock(mutex_);
    Stmt s(db_,
           "SELECT id, kind, name, path, created, modified, tags, notes, sample_rate FROM items WHERE (?1 = '' OR kind = ?1) "
           "AND (?2 = '' OR name LIKE '%' || ?2 || '%' OR tags LIKE '%' || ?2 || '%' OR notes LIKE '%' || ?2 || '%') "
           "ORDER BY modified DESC;");
    s.bind(1, kind).bind(2, text);
    while (s.step()) {
        LibraryItem i;
        i.id = s.integer(0);
        i.kind = s.text(1);
        i.name = s.text(2);
        i.path = s.text(3);
        i.createdUtc = s.text(4);
        i.modifiedUtc = s.text(5);
        i.tags = s.text(6);
        i.notes = s.text(7);
        i.sampleRate = s.real(8);
        r.push_back(std::move(i));
    }
    return r;
}

bool DataLibrary::removeItem(std::int64_t id) {
    if (!db_) return false;
    std::lock_guard lock(mutex_);
    Stmt s(db_, "DELETE FROM items WHERE id = ?;");
    s.bind(1, id);
    return s.run();
}

namespace {
nlohmann::json calToJson(const engine::Calibration& c) {
    return {{"valid", c.valid},         {"offsetDb", c.offsetDb},         {"method", c.method},
            {"referenceLevelDb", c.referenceLevelDb}, {"referenceFrequencyHz", c.referenceFrequencyHz},
            {"measuredDbfs", c.measuredDbfs}, {"timestampUtc", c.timestampUtc}, {"microphone", c.microphone},
            {"serial", c.serial},       {"sensitivityMvPerPa", c.sensitivityMvPerPa}, {"inputGainDb", c.inputGainDb},
            {"notes", c.notes}};
}
engine::Calibration calFromJson(const nlohmann::json& j) {
    engine::Calibration c;
    c.valid = j.value("valid", false);
    c.offsetDb = j.value("offsetDb", 0.0);
    c.method = j.value("method", "");
    c.referenceLevelDb = j.value("referenceLevelDb", 94.0);
    c.referenceFrequencyHz = j.value("referenceFrequencyHz", 1000.0);
    c.measuredDbfs = j.value("measuredDbfs", 0.0);
    c.timestampUtc = j.value("timestampUtc", "");
    c.microphone = j.value("microphone", "");
    c.serial = j.value("serial", "");
    c.sensitivityMvPerPa = j.value("sensitivityMvPerPa", 0.0);
    c.inputGainDb = j.value("inputGainDb", 0.0);
    c.notes = j.value("notes", "");
    return c;
}
}  // namespace

std::int64_t DataLibrary::addCalibration(const std::string& key, const engine::Calibration& c) {
    if (!db_) return 0;
    std::lock_guard lock(mutex_);
    Stmt s(db_, "INSERT INTO calibrations (channel_key, json, verification, deviation_db, created) VALUES (?,?,0,0,?);");
    s.bind(1, key).bind(2, calToJson(c).dump()).bind(3, nowUtc());
    return s.run() ? sqlite3_last_insert_rowid(db_) : 0;
}

std::int64_t DataLibrary::addVerification(const std::string& key, const engine::Calibration& c, double dev) {
    if (!db_) return 0;
    std::lock_guard lock(mutex_);
    Stmt s(db_, "INSERT INTO calibrations (channel_key, json, verification, deviation_db, created) VALUES (?,?,1,?,?);");
    s.bind(1, key).bind(2, calToJson(c).dump()).bind(3, dev).bind(4, nowUtc());
    return s.run() ? sqlite3_last_insert_rowid(db_) : 0;
}

std::vector<CalibrationRecord> DataLibrary::calibrationHistory(const std::string& key) const {
    std::vector<CalibrationRecord> r;
    if (!db_) return r;
    std::lock_guard lock(mutex_);
    Stmt s(db_, "SELECT id, channel_key, json, verification, deviation_db FROM calibrations WHERE (?1 = '' OR channel_key = ?1) ORDER BY id DESC;");
    s.bind(1, key);
    while (s.step()) {
        CalibrationRecord c;
        c.id = s.integer(0);
        c.channelKey = s.text(1);
        try {
            c.calibration = calFromJson(nlohmann::json::parse(s.text(2)));
        } catch (...) {
        }
        c.isVerification = s.integer(3) != 0;
        c.verificationDeviationDb = s.real(4);
        r.push_back(std::move(c));
    }
    return r;
}

std::int64_t DataLibrary::createSplLog(SplLogInfo info) {
    if (!db_) return 0;
    std::lock_guard lock(mutex_);
    Stmt s(db_,
           "INSERT INTO spl_logs (name, started, stopped, interval_s, channel, calibrated, offset_db, compensation_db, "
           "compensation_note, octave_centers, notes, genesis) VALUES (?,?,'',?,?,?,?,?,?,?,?,'');");
    s.bind(1, info.name).bind(2, info.startedUtc).bind(3, info.intervalSeconds).bind(4, info.channel);
    s.bind(5, info.calibrated ? 1 : 0).bind(6, info.calibrationOffsetDb).bind(7, info.compensationDb).bind(8, info.compensationNote);
    s.bind(9, joinNumbers(info.octaveCenters, 1)).bind(10, info.notes);
    if (!s.run()) {
        error_ = sqlite3_errmsg(db_);
        return 0;
    }
    info.id = sqlite3_last_insert_rowid(db_);
    Stmt g(db_, "UPDATE spl_logs SET genesis = ? WHERE id = ?;");
    g.bind(1, genesis(info)).bind(2, info.id);
    g.run();
    return info.id;
}

std::string DataLibrary::canonical(const SplLogEntry& e) {
    return std::format("{}|{}|{}|{:.3f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{}|{}|{:.2f}", e.seq, e.timeUtc, e.type,
                       e.seconds, r2(e.laeq), r2(e.lceq), r2(e.lzeq), r2(e.lafMax), r2(e.lasMax), r2(e.lafMin), r2(e.lapk), r2(e.lcpk),
                       r2(e.lzpk), joinNumbers(e.octaveLeq, 2), e.text, r2(e.level));
}

bool DataLibrary::appendEntry(std::int64_t logId, SplLogEntry e) {
    if (!db_) return false;
    std::lock_guard lock(mutex_);
    std::string prev;
    {
        Stmt q(db_, "SELECT seq, hash FROM spl_entries WHERE log_id = ? ORDER BY seq DESC LIMIT 1;");
        q.bind(1, logId);
        if (q.step()) {
            e.seq = q.integer(0) + 1;
            prev = q.text(1);
        } else {
            Stmt g(db_, "SELECT genesis FROM spl_logs WHERE id = ?;");
            g.bind(1, logId);
            if (!g.step()) return false;
            e.seq = 0;
            prev = g.text(0);
        }
    }
    // Round values exactly as hashed so the stored row reproduces the canonical text.
    for (double* v : {&e.laeq, &e.lceq, &e.lzeq, &e.lafMax, &e.lasMax, &e.lafMin, &e.lapk, &e.lcpk, &e.lzpk, &e.level}) *v = r2(*v);
    for (double& v : e.octaveLeq) v = r2(v);
    e.seconds = std::round(e.seconds * 1000.0) / 1000.0;
    e.hash = Sha256::hex(prev + "|" + canonical(e));
    Stmt s(db_,
           "INSERT INTO spl_entries (log_id, seq, t, type, seconds, laeq, lceq, lzeq, lafmax, lasmax, lafmin, lapk, lcpk, lzpk, "
           "octaves, text, level, hash) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);");
    s.bind(1, logId).bind(2, e.seq).bind(3, e.timeUtc).bind(4, e.type).bind(5, e.seconds).bind(6, e.laeq).bind(7, e.lceq);
    s.bind(8, e.lzeq).bind(9, e.lafMax).bind(10, e.lasMax).bind(11, e.lafMin).bind(12, e.lapk).bind(13, e.lcpk).bind(14, e.lzpk);
    s.bind(15, joinNumbers(e.octaveLeq, 2)).bind(16, e.text).bind(17, e.level).bind(18, e.hash);
    if (!s.run()) {
        error_ = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DataLibrary::appendSplRecord(std::int64_t logId, const engine::SplIntervalRecord& r, const std::string& t) {
    SplLogEntry e;
    e.timeUtc = t;
    e.type = "record";
    // A partial interval was closed early because the input stopped; `seconds` holds the audio it covers.
    if (r.partial) e.text = "partial interval: input lost";
    e.seconds = r.interval.seconds;
    e.laeq = r.interval.laeq;
    e.lceq = r.interval.lceq;
    e.lzeq = r.interval.lzeq;
    e.lafMax = r.interval.lafMax;
    e.lasMax = r.interval.lasMax;
    e.lafMin = r.interval.lafMin;
    e.lapk = r.interval.lapk;
    e.lcpk = r.interval.lcpk;
    e.lzpk = r.interval.lzpk;
    e.octaveLeq = r.interval.octaveLeq;
    return appendEntry(logId, std::move(e));
}

bool DataLibrary::appendSplEvent(std::int64_t logId, const std::string& type, const std::string& text, double level, const std::string& t) {
    SplLogEntry e;
    e.timeUtc = t;
    e.type = type;
    e.text = text;
    e.level = level;
    return appendEntry(logId, std::move(e));
}

bool DataLibrary::closeSplLog(std::int64_t logId, const std::string& t) {
    if (!db_) return false;
    appendSplEvent(logId, "stop", "logging stopped", 0.0, t);
    std::lock_guard lock(mutex_);
    Stmt s(db_, "UPDATE spl_logs SET stopped = ? WHERE id = ?;");
    s.bind(1, t).bind(2, logId);
    return s.run();
}

std::vector<SplLogInfo> DataLibrary::splLogs() const {
    std::vector<SplLogInfo> r;
    if (!db_) return r;
    std::lock_guard lock(mutex_);
    Stmt s(db_,
           "SELECT id, name, started, stopped, interval_s, channel, calibrated, offset_db, compensation_db, compensation_note, "
           "octave_centers, notes, genesis FROM spl_logs ORDER BY id DESC;");
    while (s.step()) {
        SplLogInfo i;
        i.id = s.integer(0);
        i.name = s.text(1);
        i.startedUtc = s.text(2);
        i.stoppedUtc = s.text(3);
        i.intervalSeconds = s.real(4);
        i.channel = s.text(5);
        i.calibrated = s.integer(6) != 0;
        i.calibrationOffsetDb = s.real(7);
        i.compensationDb = s.real(8);
        i.compensationNote = s.text(9);
        i.octaveCenters = splitNumbers(s.text(10));
        i.notes = s.text(11);
        i.genesisHash = s.text(12);
        r.push_back(std::move(i));
    }
    return r;
}

std::optional<SplLogInfo> DataLibrary::splLog(std::int64_t id) const {
    for (auto& l : splLogs())
        if (l.id == id) return l;
    return std::nullopt;
}

std::vector<SplLogEntry> DataLibrary::splEntries(std::int64_t logId, std::int64_t afterSeq, std::size_t limit) const {
    std::vector<SplLogEntry> r;
    if (!db_) return r;
    std::lock_guard lock(mutex_);
    Stmt s(db_,
           "SELECT seq, t, type, seconds, laeq, lceq, lzeq, lafmax, lasmax, lafmin, lapk, lcpk, lzpk, octaves, text, level, hash "
           "FROM spl_entries WHERE log_id = ? AND seq > ? ORDER BY seq LIMIT ?;");
    s.bind(1, logId).bind(2, afterSeq).bind(3, static_cast<std::int64_t>(limit));
    while (s.step()) {
        SplLogEntry e;
        e.seq = s.integer(0);
        e.timeUtc = s.text(1);
        e.type = s.text(2);
        e.seconds = s.real(3);
        e.laeq = s.real(4);
        e.lceq = s.real(5);
        e.lzeq = s.real(6);
        e.lafMax = s.real(7);
        e.lasMax = s.real(8);
        e.lafMin = s.real(9);
        e.lapk = s.real(10);
        e.lcpk = s.real(11);
        e.lzpk = s.real(12);
        e.octaveLeq = splitNumbers(s.text(13));
        e.text = s.text(14);
        e.level = s.real(15);
        e.hash = s.text(16);
        r.push_back(std::move(e));
    }
    return r;
}

SplIntegrityReport DataLibrary::verifySplLog(std::int64_t logId) const {
    SplIntegrityReport rep;
    const auto info = splLog(logId);
    if (!info) {
        rep.message = "log not found";
        return rep;
    }
    if (genesis(*info) != info->genesisHash) {
        rep.message = "log header was modified";
        rep.firstBadSeq = -2;
        return rep;
    }
    std::string prev = info->genesisHash;
    std::int64_t expect = 0;
    for (const auto& e : splEntries(logId)) {
        ++rep.entries;
        if (e.seq != expect) {
            rep.firstBadSeq = expect;
            rep.message = std::format("entry {} is missing", expect);
            return rep;
        }
        if (Sha256::hex(prev + "|" + canonical(e)) != e.hash) {
            rep.firstBadSeq = e.seq;
            rep.message = std::format("entry {} was modified", e.seq);
            return rep;
        }
        prev = e.hash;
        ++expect;
    }
    rep.ok = true;
    rep.message = std::format("{} entries verified", rep.entries);
    return rep;
}

bool DataLibrary::exportSplLogCsv(std::int64_t logId, const std::filesystem::path& path, std::string* error) const {
    const auto info = splLog(logId);
    if (!info) {
        if (error) *error = "log not found";
        return false;
    }
    std::ofstream o(path);
    if (!o) {
        if (error) *error = "cannot write " + path.string();
        return false;
    }
    const auto integrity = verifySplLog(logId);
    o << "# AETHER SPL log: " << info->name << "\n# started: " << info->startedUtc << "\n# stopped: " << info->stoppedUtc
      << "\n# channel: " << info->channel << "\n# levels: " << (info->calibrated ? "dB SPL (software calibration)" : "dBFS (uncalibrated)")
      << "\n# location compensation: " << std::format("{:+.1f} dB", info->compensationDb) << " " << info->compensationNote
      << "\n# integrity: " << (integrity.ok ? "verified, " : "FAILED, ") << integrity.message << "\n";
    o << "seq,time_utc,type,seconds,LAeq,LCeq,LZeq,LAFmax,LASmax,LAFmin,LApk,LCpk,LZpk";
    for (double c : info->octaveCenters) o << std::format(",Leq_{:g}Hz", c);
    o << ",text,hash\n";
    for (const auto& e : splEntries(logId)) {
        o << std::format("{},{},{},{:.3f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f}", e.seq, e.timeUtc, e.type, e.seconds,
                         e.laeq, e.lceq, e.lzeq, e.lafMax, e.lasMax, e.lafMin, e.lapk, e.lcpk, e.lzpk);
        for (std::size_t b = 0; b < info->octaveCenters.size(); ++b) o << std::format(",{:.2f}", b < e.octaveLeq.size() ? e.octaveLeq[b] : 0.0);
        std::string text = e.text;
        for (char& c : text)
            if (c == ',' || c == '\n') c = ' ';
        o << "," << text << "," << e.hash << "\n";
    }
    return static_cast<bool>(o);
}

bool DataLibrary::exportSplLogJson(std::int64_t logId, const std::filesystem::path& path, std::string* error) const {
    const auto info = splLog(logId);
    if (!info) {
        if (error) *error = "log not found";
        return false;
    }
    nlohmann::json entries = nlohmann::json::array();
    for (const auto& e : splEntries(logId))
        entries.push_back({{"seq", e.seq},       {"time", e.timeUtc},   {"type", e.type},     {"seconds", e.seconds},
                           {"LAeq", e.laeq},     {"LCeq", e.lceq},      {"LZeq", e.lzeq},     {"LAFmax", e.lafMax},
                           {"LASmax", e.lasMax}, {"LAFmin", e.lafMin},  {"LApk", e.lapk},     {"LCpk", e.lcpk},
                           {"LZpk", e.lzpk},     {"octaveLeq", e.octaveLeq}, {"text", e.text}, {"level", e.level},
                           {"hash", e.hash}});
    const auto integrity = verifySplLog(logId);
    nlohmann::json j = {{"format", "AETHER SPL log"},
                        {"name", info->name},
                        {"started", info->startedUtc},
                        {"stopped", info->stoppedUtc},
                        {"channel", info->channel},
                        {"calibrated", info->calibrated},
                        {"calibrationOffsetDb", info->calibrationOffsetDb},
                        {"compensationDb", info->compensationDb},
                        {"compensationNote", info->compensationNote},
                        {"intervalSeconds", info->intervalSeconds},
                        {"octaveCenters", info->octaveCenters},
                        {"genesisHash", info->genesisHash},
                        {"integrity", {{"ok", integrity.ok}, {"message", integrity.message}}},
                        {"entries", entries}};
    std::ofstream o(path);
    if (!o) {
        if (error) *error = "cannot write " + path.string();
        return false;
    }
    o << j.dump(1);
    return static_cast<bool>(o);
}

// ------------------------------------------------------------------------------------------------
SplLogger::SplLogger(DataLibrary& lib) : lib_(lib), thread_([this] { run(); }) {}

SplLogger::~SplLogger() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

std::int64_t SplLogger::start(SplLogInfo info) {
    if (info.startedUtc.empty()) info.startedUtc = nowUtc();
    const auto id = lib_.createSplLog(info);
    if (id) event(id, "start", "logging started");
    return id;
}

void SplLogger::stop(std::int64_t logId) {
    Item it;
    it.log = logId;
    it.close = true;
    it.time = nowUtc();
    {
        std::lock_guard lock(mutex_);
        queue_.push_back(std::move(it));
    }
    cv_.notify_one();
}

void SplLogger::push(std::int64_t logId, const engine::SplIntervalRecord& r) {
    Item it;
    it.log = logId;
    it.record = r;
    it.time = nowUtc();
    {
        std::lock_guard lock(mutex_);
        queue_.push_back(std::move(it));
    }
    cv_.notify_one();
}

void SplLogger::event(std::int64_t logId, std::string type, std::string text, double level) {
    Item it;
    it.log = logId;
    it.isRecord = false;
    it.type = std::move(type);
    it.text = std::move(text);
    it.level = level;
    it.time = nowUtc();
    {
        std::lock_guard lock(mutex_);
        queue_.push_back(std::move(it));
    }
    cv_.notify_one();
}

void SplLogger::flush() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [&] { return queue_.empty() && !busy_; });
}

void SplLogger::run() {
    std::unique_lock lock(mutex_);
    while (true) {
        cv_.wait(lock, [&] { return stop_ || !queue_.empty(); });
        if (queue_.empty() && stop_) break;
        Item it = std::move(queue_.front());
        queue_.pop_front();
        busy_ = true;
        lock.unlock();
        if (it.close)
            lib_.closeSplLog(it.log, it.time);
        else if (it.isRecord)
            lib_.appendSplRecord(it.log, it.record, it.time);
        else
            lib_.appendSplEvent(it.log, it.type, it.text, it.level, it.time);
        lock.lock();
        busy_ = false;
        if (queue_.empty()) idle_.notify_all();
    }
}

}  // namespace aether::data
