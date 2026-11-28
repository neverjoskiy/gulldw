// GullDW - PS4 Multi-Thread Downloader
// downloader.hpp - multi-connection segment downloader with resume support
//
// - Splits the file into segments; each worker thread owns one HTTP connection
//   and streams its segment into the shared file descriptor with pwrite()
//   (offset-addressed writes are thread-safe, no corruption).
// - Progress metadata is persisted next to the target file as <name>.gulldw
//   and is loaded again when the same URL is re-added (resume), or on app
//   start when meta files are found in /data/pkg.
#pragma once
#include <time.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dl {

constexpr int MAX_WORKERS = 16;
constexpr const char* PKG_DIR = "/data/pkg";
constexpr const char* APP_DATA_DIR = "/data/gulldw";
constexpr const char* LIBRARY_FILE = "/data/gulldw/library.txt";

enum class State {
    Queued = 0,    // waiting for its setup thread
    Running = 1,   // workers active
    Done = 2,      // fully downloaded, ready to install
    Failed = 3,    // unrecoverable error (meta kept for retry)
    Stopped = 4,   // cancelled by user (meta kept, resumable)
    Installing = 5,// BGFT task registered, PS4 is installing
    Installed = 6,
    InstallFailed = 7,
};

const char* state_name(State s);

struct WorkerView {
    uint64_t segTotal = 0;
    uint64_t segDone = 0;
    bool active = false;
};

struct JobView {
    uint64_t id = 0;
    std::string url;
    std::string name;
    std::string path;
    uint64_t total = 0;
    uint64_t downloaded = 0;
    double speedBps = 0.0;
    uint64_t etaSec = 0;
    int threads = 0;
    State state = State::Queued;
    std::string error;
    std::vector<WorkerView> workers;
    uint64_t addedAt = 0;
};

struct Segment {
    uint64_t start = 0;    // inclusive
    uint64_t end = 0;      // inclusive
    uint64_t done = 0;     // bytes already written for this segment
    bool finished = false;
};

struct Job {
    uint64_t id = 0;
    std::string url;
    std::string name;
    std::string path;
    std::string metaPath;
    uint64_t total = 0;
    int threads = 8;
    bool ranges = true;       // server supports Range
    bool sizeKnown = true;    // false -> single-stream until EOF
    std::atomic<uint64_t> downloaded{0};
    std::atomic<int> state{(int)State::Queued};
    std::atomic<bool> cancelFlag{false};
    std::atomic<int> activeWorkers{0};
    int fd = -1;
    std::vector<Segment> segments;
    std::mutex segM;
    std::atomic<uint64_t> workerBytes[MAX_WORKERS] = {};
    std::atomic<uint64_t> workerSegTotal[MAX_WORKERS] = {};
    int workerSegIdx[MAX_WORKERS] = {};
    std::vector<uint8_t> segAttempts;
    int bgftTaskId = -1;
    std::string bgftContentId;
    // speed sampling
    std::mutex sampleM;
    uint64_t lastSampleMs = 0;
    uint64_t lastSampleBytes = 0;
    double speedBps = 0.0;
    // error is written by setup/worker threads while list() copies it for
    // every /api/status poll - std::string is not race-safe (a torn copy
    // poisons the heap and crashes later). Guarded with errM on every access.
    std::mutex errM;
    std::string error;
    uint64_t addedAt = 0;

    Job() = default;
    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;
};

class Downloader {
public:
    bool init(std::string& errText);
    void shutdown();

    // Adds a download (returns job id, 0 on immediate rejection).
    // Re-adding a URL that has a resume meta file continues that download.
    uint64_t add(const std::string& url, int threads, const std::string& nameOverride,
                 std::string& errText);

    bool stop(uint64_t id, std::string& errText);
    bool remove(uint64_t id, std::string& errText);      // removes list entry (stops if running)
    bool resume(uint64_t id, std::string& errText);      // resumes Stopped/Failed job
    bool install(uint64_t id, std::string& errText);     // registers BGFT install task
    bool poll_install(uint64_t id, bool* inProgress, std::string& errText);

    // Snapshot for UI / web API. Speed is sampled against nowMs.
    std::vector<JobView> list();
    bool get(uint64_t id, JobView& out);

    int total_workers_running() const { return g_workers.load(); }

private:
    struct Impl;
    std::shared_ptr<Impl> impl;
    static std::atomic<int> g_workers;
};

} // namespace dl
