// GullDW - PS4 Multi-Thread Downloader
// downloader.cpp
#include "downloader.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include "bgft_installer.hpp"
#include "http_client.hpp"
#include "log.hpp"
#include "util.hpp"

namespace dl {

std::atomic<int> Downloader::g_workers{0};

namespace {

const uint64_t MIN_SEG_SIZE = 2ULL * 1024 * 1024; // 2 MB
const int MAX_SEG_ATTEMPTS = 4;
const uint64_t META_SAVE_INTERVAL_MS = 1500;

const char* state_name_impl(State s) {
    switch (s) {
    case State::Queued: return "queued";
    case State::Running: return "running";
    case State::Done: return "done";
    case State::Failed: return "failed";
    case State::Stopped: return "stopped";
    case State::Installing: return "installing";
    case State::Installed: return "installed";
    case State::InstallFailed: return "install_failed";
    }
    return "?";
}

} // namespace

const char* state_name(State s) {
    return state_name_impl(s);
}

struct Downloader::Impl {
    std::map<uint64_t, std::shared_ptr<Job>> jobs;
    std::map<uint64_t, std::vector<std::thread>> workers;
    std::mutex jobsM;
    std::atomic<uint64_t> nextId{1};
    std::atomic<bool> shuttingDown{false};
    uint64_t lastMetaSaveMs = 0;
    std::mutex metaM; // guards lastMetaSaveMs (persist_meta runs on worker threads)

    std::string pkgDir = PKG_DIR;
    std::string libraryFile = LIBRARY_FILE;

    void spawn_workers(std::shared_ptr<Job> job, const std::vector<int>& segIdxs);
    void worker_loop(std::shared_ptr<Job> job, int workerIdx);
    bool download_segment(std::shared_ptr<Job> job, int segIdx, int workerIdx);
    void persist_meta(std::shared_ptr<Job> job, bool force);
    void finish_job(std::shared_ptr<Job> job, State finalState);
    void load_library();
    void scan_resume_metas();
    bool setup_job(std::shared_ptr<Job> job, bool isResume, std::string& errText);
};

// ---------------- meta (resume file) ----------------

static bool save_meta(Job& job) {
    std::string s;
    s += "gulldw_v1\n";
    s += "url " + job.url + "\n";
    s += "name " + job.name + "\n";
    s += util::sprintf_str("total %llu\n", (unsigned long long)job.total);
    s += util::sprintf_str("threads %d\n", job.threads);
    s += util::sprintf_str("ranges %d\n", job.ranges ? 1 : 0);
    s += util::sprintf_str("sizeknown %d\n", job.sizeKnown ? 1 : 0);
    std::lock_guard<std::mutex> g(job.segM);
    for (size_t i = 0; i < job.segments.size(); i++) {
        const Segment& sg = job.segments[i];
        s += util::sprintf_str("seg %zu %llu %llu %llu %d\n", i, (unsigned long long)sg.start,
                               (unsigned long long)sg.end, (unsigned long long)sg.done,
                               sg.finished ? 1 : 0);
    }
    return util::atomic_write_text(job.metaPath, s);
}

static bool load_meta(Job& job) {
    std::string data;
    if (!util::read_text_file(job.metaPath, data)) return false;
    std::vector<std::string> lines = util::split(data, '\n');
    if (lines.empty() || lines[0] != "gulldw_v1") return false;
    for (const auto& raw : lines) {
        std::string line = util::trim(raw);
        if (line.empty()) continue;
        std::vector<std::string> t = util::split(line, ' ');
        if (t.empty()) continue;
        if (t[0] == "url" && t.size() >= 2) {
            job.url = line.substr(4);
        } else if (t[0] == "name" && t.size() >= 2) {
            job.name = line.substr(5);
        } else if (t[0] == "total" && t.size() == 2) {
            job.total = strtoull(t[1].c_str(), nullptr, 10);
        } else if (t[0] == "threads" && t.size() == 2) {
            job.threads = atoi(t[1].c_str());
        } else if (t[0] == "ranges" && t.size() == 2) {
            job.ranges = t[1] == "1";
        } else if (t[0] == "sizeknown" && t.size() == 2) {
            job.sizeKnown = t[1] == "1";
        } else if (t[0] == "seg" && t.size() == 6) {
            size_t idx = (size_t)strtoull(t[1].c_str(), nullptr, 10);
            if (idx >= job.segments.size()) continue;
            job.segments[idx].start = strtoull(t[2].c_str(), nullptr, 10);
            job.segments[idx].end = strtoull(t[3].c_str(), nullptr, 10);
            job.segments[idx].done = strtoull(t[4].c_str(), nullptr, 10);
            job.segments[idx].finished = t[5] == "1";
        }
    }
    return true;
}

// ---------------- job lifecycle ----------------

bool Downloader::Impl::setup_job(std::shared_ptr<Job> job, bool isResume, std::string& errText) {
    // Probe the URL unless we are resuming from meta (then trust the meta).
    if (!isResume) {
        httpx::ProbeResult pr = httpx::probe(job->url);
        if (!pr.ok) {
            errText = "probe failed: " + (pr.errText.empty() ? httpx::err_text(pr.err) : pr.errText);
            return false;
        }
        if (pr.ranges) {
            job->ranges = true;
            job->sizeKnown = true;
            job->total = pr.size;
        } else {
            job->ranges = false;
            job->sizeKnown = pr.sizeKnown;
            job->total = pr.sizeKnown ? pr.size : 0;
            job->threads = 1; // no range support -> single connection
        }
    }

    if (!job->sizeKnown) {
        // stream mode: one virtual segment, end unknown
        Segment sg;
        sg.start = 0;
        sg.end = (uint64_t)-2; // "unknown", worker stops at EOF
        sg.done = 0;
        job->segments.clear();
        job->segments.push_back(sg);
        job->segAttempts.assign(job->segments.size(), 0);
    } else if (job->ranges && !isResume) {
        // split into segments: ~3 per requested thread, clamped to size
        int nseg = std::max(1, job->threads * 3);
        if ((uint64_t)nseg * MIN_SEG_SIZE > job->total)
            nseg = std::max(1, (int)(job->total / MIN_SEG_SIZE));
        if (nseg > 64) nseg = 64;
        uint64_t segSize = job->total / (uint64_t)nseg;
        job->segments.clear();
        uint64_t ofs = 0;
        for (int i = 0; i < nseg; i++) {
            Segment sg;
            sg.start = ofs;
            sg.end = (i == nseg - 1) ? (job->total - 1) : (ofs + segSize - 1);
            ofs = sg.end + 1;
            job->segments.push_back(sg);
        }
        job->segAttempts.assign(job->segments.size(), 0);
    }

    // open output file
    if (job->fd < 0) {
        job->fd = open(job->path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
        if (job->fd < 0) {
            errText = "open(" + job->path + ") failed: " + strerror(errno);
            return false;
        }
    }
    if (job->sizeKnown && job->total > 0) {
        // Pre-allocate on the HDD so all threads can pwrite safely.
        if (ftruncate(job->fd, (off_t)job->total) != 0 && !isResume) {
            LOGW("ftruncate(%s) failed: %s", job->path.c_str(), strerror(errno));
        }
    }

    // initial downloaded counter = sum of finished/partial bytes
    uint64_t total_done = 0;
    {
        std::lock_guard<std::mutex> g(job->segM);
        for (const auto& sg : job->segments) total_done += sg.done;
    }
    job->downloaded.store(total_done);
    save_meta(*job);

    // spawn workers
    std::vector<int> pending;
    {
        std::lock_guard<std::mutex> g(job->segM);
        for (size_t i = 0; i < job->segments.size(); i++)
            if (!job->segments[i].finished) pending.push_back((int)i);
    }
    if (pending.empty()) {
        finish_job(job, State::Done);
        return true;
    }
    int nworkers = std::min<int>((int)pending.size(), std::max(1, job->threads));
    nworkers = std::min(nworkers, MAX_WORKERS);

    // spawn outside jobsM, then move into the map under lock
    std::vector<std::thread> spawned;
    spawned.reserve((size_t)nworkers);
    for (int w = 0; w < nworkers; w++)
        spawned.emplace_back([this, job, w]() { worker_loop(job, w); });
    {
        std::lock_guard<std::mutex> g(jobsM);
        std::vector<std::thread>& v = workers[job->id];
        for (auto& th : spawned) v.push_back(std::move(th));
    }
    job->state.store((int)State::Running);
    return true;
}

void Downloader::Impl::worker_loop(std::shared_ptr<Job> job, int workerIdx) {
    g_workers.fetch_add(1);
    job->activeWorkers.fetch_add(1);

    while (!job->cancelFlag.load() && !shuttingDown.load()) {
        int segIdx = -1;
        {
            std::lock_guard<std::mutex> g(job->segM);
            for (size_t i = 0; i < job->segments.size(); i++) {
                if (!job->segments[i].finished) {
                    segIdx = (int)i;
                    job->workerSegIdx[workerIdx] = segIdx;
                    break;
                }
            }
            if (segIdx >= 0) {
                Segment& sg = job->segments[(size_t)segIdx];
                uint64_t t = (job->sizeKnown && sg.end != (uint64_t)-2) ? sg.end - sg.start + 1 : 0;
                job->workerSegTotal[workerIdx].store(t);
            }
        }
        if (segIdx < 0) break; // no more work

        bool ok = download_segment(job, segIdx, workerIdx);
        job->workerBytes[workerIdx].store(0);
        job->workerSegTotal[workerIdx].store(0);
        job->workerSegIdx[workerIdx] = -1;

        if (job->cancelFlag.load()) break;
        if (ok) {
            bool allDone = false;
            {
                std::lock_guard<std::mutex> g(job->segM);
                job->segments[(size_t)segIdx].finished = true;
                allDone = true;
                for (const auto& sg : job->segments)
                    if (!sg.finished) { allDone = false; break; }
            }
            if (allDone) {
                finish_job(job, State::Done);
                break;
            }
        } else {
            {
                std::lock_guard<std::mutex> g(job->segM);
                uint8_t& att = job->segAttempts[(size_t)segIdx];
                att++;
                if (att >= MAX_SEG_ATTEMPTS) {
                    std::lock_guard<std::mutex> g(job->errM);
                    job->error = util::sprintf_str("segment %d failed after %d attempts", segIdx,
                                                   (int)att);
                }
            }
            // another worker will observe failure via attempts counter; back off a bit
            for (int i = 0; i < 20 && !job->cancelFlag.load(); i++) {
                struct timespec ts = {0, 100 * 1000 * 1000};
                nanosleep(&ts, nullptr);
            }
        }
    }

    job->activeWorkers.fetch_sub(1);
    g_workers.fetch_sub(1);

    // If the job failed hard and no worker is left, mark FAILED.
    if (!job->cancelFlag.load() && job->activeWorkers.load() == 0 &&
        job->state.load() == (int)State::Running) {
        bool hardFail = false;
        {
            std::lock_guard<std::mutex> g(job->segM);
            for (const auto& sg : job->segments) {
                if (!sg.finished) {
                    hardFail = job->segAttempts[&sg - job->segments.data()] >= MAX_SEG_ATTEMPTS;
                    break;
                }
            }
        }
        if (hardFail) {
            job->state.store((int)State::Failed);
            close(job->fd);
            job->fd = -1;
            save_meta(*job);
            {
                std::lock_guard<std::mutex> g(job->errM);
                LOGE("job %llu FAILED: %s", (unsigned long long)job->id, job->error.c_str());
            }
        }
    }
}

bool Downloader::Impl::download_segment(std::shared_ptr<Job> job, int segIdx, int workerIdx) {
    uint64_t segStart, segEnd, segDone;
    {
        std::lock_guard<std::mutex> g(job->segM);
        const Segment& sg = job->segments[(size_t)segIdx];
        segStart = sg.start;
        segEnd = sg.end;
        segDone = sg.done;
    }

    for (int attempt = 0; attempt < MAX_SEG_ATTEMPTS; attempt++) {
        if (job->cancelFlag.load()) return false;

        uint64_t from = segStart + segDone;
        bool streamMode = (!job->sizeKnown) || segEnd == (uint64_t)-2;
        uint64_t expected = streamMode ? 0 : (segEnd - from + 1);
        if (!streamMode && from > segEnd) {
            // segment already complete (crash after write, before meta save)
            std::lock_guard<std::mutex> g(job->segM);
            job->segments[(size_t)segIdx].finished = true;
            return true;
        }

        std::string range;
        if (job->ranges && from > 0) {
            if (streamMode)
                range = util::sprintf_str("bytes=%llu-", (unsigned long long)from);
            else
                range = util::sprintf_str("bytes=%llu-%llu", (unsigned long long)from,
                                          (unsigned long long)segEnd);
        } else if (job->ranges && !streamMode) {
            range = util::sprintf_str("bytes=%llu-%llu", (unsigned long long)from,
                                      (unsigned long long)segEnd);
        }

        uint64_t cur = from;
        uint64_t received = 0;
        bool serverIgnoredRange = false;
        bool netFail = false;
        bool gotEof = false;

        httpx::Callbacks cb;
        cb.on_head = [&](int status, const httpx::ResponseHead& head /*unused*/) -> bool {
            (void)head;
            if (status == 200 && !range.empty()) serverIgnoredRange = true;
            if (status == 416) return true; // range satisfied - will finalize below
            return status >= 200 && status < 300;
        };
        cb.on_body = [&](const char* data, size_t len) -> bool {
            if (job->cancelFlag.load()) return false;
            if (serverIgnoredRange) {
                // Only tolerable when we asked for the very start of a fresh file.
                if (from == 0 && cur == 0 && job->threads == 1) {
                    // ok: writing from 0
                } else {
                    return false;
                }
            }
            size_t toWrite = len;
            if (!streamMode && !serverIgnoredRange) {
                uint64_t remain = expected - received;
                if ((uint64_t)len > remain) toWrite = (size_t)remain;
            }
            ssize_t wr = pwrite(job->fd, data, toWrite, (off_t)cur);
            if (wr < 0 || (uint64_t)wr != toWrite) {
                LOGE("pwrite failed: %s (job %llu)", strerror(errno), (unsigned long long)job->id);
                return false;
            }
            cur += toWrite;
            received += toWrite;
            job->downloaded.fetch_add(toWrite);
            job->workerBytes[workerIdx].fetch_add(toWrite);
            {
                std::lock_guard<std::mutex> g(job->segM);
                job->segments[(size_t)segIdx].done = cur - segStart;
            }
            if (!streamMode && received >= expected) return false; // got everything
            return true;
        };

        httpx::ResponseHead head;
        httpx::Err e = httpx::get(job->url, range, 5, cb, &head, nullptr);

        if (job->cancelFlag.load()) return false;

        if (e == httpx::Err::Aborted && !serverIgnoredRange) {
            // either cancel (checked above) or we stopped after `expected` bytes
            uint64_t want = streamMode ? 0 : expected;
            if (streamMode || received >= want) {
                segDone = cur - segStart;
                {
                    std::lock_guard<std::mutex> g(job->segM);
                    job->segments[(size_t)segIdx].done = segDone;
                }
                persist_meta(job, true);
                return true; // segment complete
            }
            netFail = true;
        } else if (e == httpx::Err::Aborted && serverIgnoredRange) {
            // 200 full-file response in multi-thread mode: fail this attempt
            netFail = true;
        } else if (head.status == 416) {
            // Range Not Satisfiable: the segment is already fully written
            std::lock_guard<std::mutex> g(job->segM);
            job->segments[(size_t)segIdx].finished = true;
            return true;
        } else if (e != httpx::Err::None) {
            netFail = true;
        } else {
            // clean HTTP end
            uint64_t want = streamMode ? 0 : expected;
            if (streamMode) gotEof = true;
            if (streamMode || received >= want) {
                segDone = cur - segStart;
                {
                    std::lock_guard<std::mutex> g(job->segM);
                    job->segments[(size_t)segIdx].done = segDone;
                }
                if (streamMode && gotEof) {
                    // total = final size; update job
                    job->total = cur;
                    job->sizeKnown = true;
                }
                persist_meta(job, true);
                return true;
            }
            netFail = true;
        }

        if (!job->cancelFlag.load() && netFail) {
            LOGW("segment %d attempt %d failed (e=%s received=%llu expected=%llu)", segIdx,
                 attempt + 1, httpx::err_text(e), (unsigned long long)received,
                 (unsigned long long)expected);
            // backoff 2s
            for (int i = 0; i < 20 && !job->cancelFlag.load(); i++) {
                struct timespec ts = {0, 100 * 1000 * 1000};
                nanosleep(&ts, nullptr);
            }
            // refresh segDone (meta may have been persisted by others)
            std::lock_guard<std::mutex> g(job->segM);
            segDone = job->segments[(size_t)segIdx].done;
        }
    }
    return false;
}

void Downloader::Impl::persist_meta(std::shared_ptr<Job> job, bool force) {
    // Called from multiple segment threads; lastMetaSaveMs is plain uint64_t.
    std::lock_guard<std::mutex> g(metaM);
    uint64_t now = util::now_ms();
    if (!force && now - lastMetaSaveMs < META_SAVE_INTERVAL_MS) return;
    lastMetaSaveMs = now;
    save_meta(*job);
}

void Downloader::Impl::finish_job(std::shared_ptr<Job> job, State finalState) {
    bool wasRunning = job->state.load() == (int)State::Running;
    job->state.store((int)finalState);
    if (finalState == State::Done) {
        // verify size then fsync
        if (job->sizeKnown && job->total > 0) {
            struct stat st;
            if (fstat(job->fd, &st) == 0 && (uint64_t)st.st_size != job->total) {
                LOGW("job %llu size mismatch: on disk %llu expected %llu",
                     (unsigned long long)job->id, (unsigned long long)st.st_size,
                     (unsigned long long)job->total);
            }
        }
        fsync(job->fd);
        close(job->fd);
        job->fd = -1;
        util::delete_file(job->metaPath);
        // append to library
        FILE* f = fopen(libraryFile.c_str(), "a");
        if (f) {
            fprintf(f, "%s|%s|%s|%llu\n", job->name.c_str(), job->path.c_str(), job->url.c_str(),
                    (unsigned long long)util::now_ms() / 1000);
            fclose(f);
        }
        LOGI("job %llu DONE: %s (%s)", (unsigned long long)job->id, job->name.c_str(),
             util::human_size(job->total).c_str());
    } else if (wasRunning) {
        save_meta(*job);
        if (job->fd >= 0) {
            close(job->fd);
            job->fd = -1;
        }
    }
    // join worker threads for this job
    std::lock_guard<std::mutex> g(jobsM);
    auto it = workers.find(job->id);
    if (it != workers.end()) {
        for (auto& th : it->second)
            if (th.joinable()) th.detach();
        workers.erase(it);
    }
}

void Downloader::Impl::load_library() {
    std::string data;
    if (!util::read_text_file(libraryFile, data)) return;
    for (const auto& raw : util::split(data, '\n')) {
        std::string line = util::trim(raw);
        if (line.empty()) continue;
        std::vector<std::string> t = util::split(line, '|');
        if (t.size() < 3) continue;
        if (!util::file_exists(t[1])) continue;
        auto job = std::make_shared<Job>();
        job->id = nextId.fetch_add(1);
        job->name = t[0];
        job->path = t[1];
        job->url = t[2];
        job->total = util::file_size(t[1]);
        job->threads = 0;
        job->state.store((int)State::Done);
        job->addedAt = util::now_ms();
        std::lock_guard<std::mutex> g(jobsM);
        jobs[job->id] = job;
    }
}

void Downloader::Impl::scan_resume_metas() {
    // Look for <name>.gulldw meta files in /data/pkg and offer them as Stopped jobs.
    DIR* dir = opendir(pkgDir.c_str());
    if (!dir) return;
    struct dirent* ent;
    std::vector<std::string> metas;
    while ((ent = readdir(dir)) != nullptr) {
        std::string n = ent->d_name;
        if (util::ends_with(n, ".gulldw")) metas.push_back(n);
    }
    closedir(dir);
    for (const auto& m : metas) {
        std::string target = m.substr(0, m.size() - strlen(".gulldw"));
        auto job = std::make_shared<Job>();
        job->id = nextId.fetch_add(1);
        job->name = target;
        job->path = pkgDir + "/" + target;
        job->metaPath = job->path + ".gulldw";
        if (!util::file_exists(job->path)) {
            util::delete_file(job->metaPath);
            continue;
        }
        if (!load_meta(*job)) {
            util::delete_file(job->metaPath);
            continue;
        }
        job->total = job->sizeKnown ? job->total : util::file_size(job->path);
        job->threads = std::min(std::max(job->threads, 1), MAX_WORKERS);
        job->state.store((int)State::Stopped);
        job->addedAt = util::now_ms();
        uint64_t done = 0;
        {
            std::lock_guard<std::mutex> g(job->segM);
            for (const auto& sg : job->segments) done += sg.done;
        }
        job->downloaded.store(done);
        LOGI("found resumable download: %s (%llu/%llu bytes)", job->name.c_str(),
             (unsigned long long)done, (unsigned long long)job->total);
        std::lock_guard<std::mutex> g(jobsM);
        jobs[job->id] = job;
    }
}

// ---------------- public API ----------------

bool Downloader::init(std::string& errText) {
    impl = std::make_shared<Impl>();
    if (!util::mkdir_p(PKG_DIR)) {
        errText = std::string("cannot create ") + PKG_DIR;
        return false;
    }
    if (!util::mkdir_p(APP_DATA_DIR)) {
        errText = std::string("cannot create ") + APP_DATA_DIR;
        return false;
    }
    impl->load_library();
    impl->scan_resume_metas();
    return true;
}

void Downloader::shutdown() {
    if (!impl) return;
    impl->shuttingDown.store(true);
    std::vector<std::shared_ptr<Job>> all;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        for (auto& kv : impl->jobs) all.push_back(kv.second);
    }
    for (auto& job : all) {
        int st = job->state.load();
        if (st == (int)State::Running || st == (int)State::Queued) {
            job->cancelFlag.store(true);
        }
    }
    // wait for threads to wrap up (they exit promptly on cancelFlag)
    for (int i = 0; i < 100; i++) {
        if (g_workers.load() == 0) break;
        struct timespec ts = {0, 50 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
    std::lock_guard<std::mutex> g(impl->jobsM);
    for (auto& kv : impl->workers)
        for (auto& th : kv.second)
            if (th.joinable()) th.detach();
    impl->workers.clear();
}

uint64_t Downloader::add(const std::string& url, int threads, const std::string& nameOverride,
                         std::string& errText) {
    if (!impl) return 0;
    std::string u = util::trim(url);
    if (!(util::starts_with(u, "http://") || util::starts_with(u, "https://"))) {
        errText = "URL must start with http:// or https://";
        return 0;
    }

    std::string name = nameOverride.empty() ? util::url_filename(u) : nameOverride;
    name = util::sanitize_filename(name);
    if (name.empty()) {
        name = util::sprintf_str("download_%s.pkg", util::now_string().c_str());
        util::replace_all(name, "-", "");
        util::replace_all(name, " ", "");
        util::replace_all(name, ":", "");
    }

    // resume path: same target file + meta present -> continue
    std::string path = std::string(PKG_DIR) + "/" + name;
    std::string metaPath = path + ".gulldw";

    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        for (auto& kv : impl->jobs) {
            if (kv.second->path == path && (kv.second->state.load() == (int)State::Stopped ||
                                            kv.second->state.load() == (int)State::Failed)) {
                job = kv.second;
                break;
            }
        }
    }

    bool isResume = false;
    if (!job && util::file_exists(metaPath) && util::file_exists(path)) {
        job = std::make_shared<Job>();
        job->name = name;
        job->path = path;
        job->metaPath = metaPath;
        if (load_meta(*job)) {
            isResume = true;
        } else {
            util::delete_file(metaPath);
            job.reset();
        }
    }

    if (!job) {
        // reject duplicates already active for the same file
        std::lock_guard<std::mutex> g(impl->jobsM);
        for (auto& kv : impl->jobs) {
            if (kv.second->path == path && (kv.second->state.load() == (int)State::Running ||
                                            kv.second->state.load() == (int)State::Queued)) {
                errText = "a download for this file is already active";
                return 0;
            }
        }
        // fresh download: if the file exists without meta we restart it
        job = std::make_shared<Job>();
        job->name = name;
        job->path = path;
        job->metaPath = metaPath;
        job->threads = threads > 0 ? threads : 8;
        if (job->threads > MAX_WORKERS) job->threads = MAX_WORKERS;
    }

    job->url = u;
    job->addedAt = util::now_ms();
    {
        std::lock_guard<std::mutex> g(job->errM);
        job->error.clear();
    }
    job->cancelFlag.store(false);
    job->state.store((int)State::Queued);

    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        if (job->id == 0) job->id = impl->nextId.fetch_add(1);
        impl->jobs[job->id] = job;
    }

    // Probe + open + spawn happens on a background thread so the web/UI call
    // returns instantly.
    uint64_t id = job->id;
    std::thread([this, job, isResume]() {
        std::string err;
        if (!impl->setup_job(job, isResume, err)) {
            std::lock_guard<std::mutex> g(job->errM);
            job->error = err;
            job->state.store((int)State::Failed);
            LOGE("job %llu setup failed: %s", (unsigned long long)job->id, err.c_str());
        }
    }).detach();

    return id;
}

bool Downloader::stop(uint64_t id, std::string& errText) {
    if (!impl) return false;
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        auto it = impl->jobs.find(id);
        if (it != impl->jobs.end()) job = it->second;
    }
    if (!job) {
        errText = "unknown job id";
        return false;
    }
    int st = job->state.load();
    if (st != (int)State::Running && st != (int)State::Queued) {
        errText = "job is not running";
        return false;
    }
    job->cancelFlag.store(true);
    job->state.store((int)State::Stopped);
    save_meta(*job);
    impl->finish_job(job, State::Stopped);
    LOGI("job %llu stopped by user (%llu/%llu bytes)", (unsigned long long)id,
         (unsigned long long)job->downloaded.load(), (unsigned long long)job->total);
    return true;
}

bool Downloader::remove(uint64_t id, std::string& errText) {
    if (!impl) return false;
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        auto it = impl->jobs.find(id);
        if (it != impl->jobs.end()) {
            int st = it->second->state.load();
            if (st == (int)State::Running || st == (int)State::Queued) {
                errText = "stop the download before removing it";
                return false;
            }
            job = it->second;
            impl->jobs.erase(it);
        }
    }
    if (!job) {
        errText = "unknown job id";
        return false;
    }
    return true;
}

bool Downloader::resume(uint64_t id, std::string& errText) {
    if (!impl) return false;
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        auto it = impl->jobs.find(id);
        if (it != impl->jobs.end()) job = it->second;
    }
    if (!job) {
        errText = "unknown job id";
        return false;
    }
    int st = job->state.load();
    if (st == (int)State::Running || st == (int)State::Queued) {
        errText = "job is already running";
        return false;
    }
    if (!util::file_exists(job->metaPath)) {
        // no meta -> treat like a fresh add of the same URL
        return add(job->url, job->threads ? job->threads : 8, job->name, errText) != 0;
    }
    job->cancelFlag.store(false);
    {
        std::lock_guard<std::mutex> g(job->errM);
        job->error.clear();
    }
    job->state.store((int)State::Queued);
    uint64_t jid = job->id;
    std::thread([this, job]() {
        std::string err;
        if (!impl->setup_job(job, true, err)) {
            std::lock_guard<std::mutex> g(job->errM);
            job->error = err;
            job->state.store((int)State::Failed);
        }
    }).detach();
    return jid != 0;
}

bool Downloader::install(uint64_t id, std::string& errText) {
    if (!impl) return false;
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        auto it = impl->jobs.find(id);
        if (it != impl->jobs.end()) job = it->second;
    }
    if (!job) {
        errText = "unknown job id";
        return false;
    }
    int st = job->state.load();
    if (st != (int)State::Done && st != (int)State::InstallFailed) {
        errText = "download is not finished";
        return false;
    }
    if (!util::file_exists(job->path)) {
        errText = "package file missing";
        return false;
    }

    std::string bgftErr;
    int taskId = -1;
    if (bgft::install_local_pkg(job->path, taskId, bgftErr)) {
        job->bgftTaskId = taskId;
        job->state.store((int)State::Installing);
        LOGI("job %llu BGFT install registered, taskId=%d", (unsigned long long)id, taskId);
        return true;
    }

    // Fallback 1: AppInstUtil direct install
    if (bgft::install_appinst(job->path, bgftErr)) {
        job->state.store((int)State::Installed);
        LOGI("job %llu installed via sceAppInstUtilAppInstallPkg", (unsigned long long)id);
        return true;
    }

    job->state.store((int)State::InstallFailed);
    errText = "install failed: " + bgftErr +
              " - the .pkg stays in " + std::string(PKG_DIR) +
              ", install it manually via Settings > Debug Settings > Package Installer";
    LOGE("job %llu install failed: %s", (unsigned long long)id, errText.c_str());
    return false;
}

bool Downloader::poll_install(uint64_t id, bool* inProgress, std::string& errText) {
    if (!impl) return false;
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        auto it = impl->jobs.find(id);
        if (it != impl->jobs.end()) job = it->second;
    }
    if (!job) {
        errText = "unknown job id";
        return false;
    }
    if (job->state.load() != (int)State::Installing || job->bgftTaskId < 0) {
        *inProgress = false;
        return true;
    }
    *inProgress = true;
    uint32_t percent = 0;
    if (bgft::get_task_progress(job->bgftTaskId, &percent, errText)) {
        job->downloaded.store((uint64_t)percent * 100); // reuse field: percent x100
        return true;
    }
    return false;
}

std::vector<JobView> Downloader::list() {
    std::vector<JobView> out;
    if (!impl) return out;
    std::vector<std::shared_ptr<Job>> snapshot;
    {
        std::lock_guard<std::mutex> g(impl->jobsM);
        for (auto& kv : impl->jobs) snapshot.push_back(kv.second);
    }
    uint64_t now = util::now_ms();
    for (auto& job : snapshot) {
        JobView v;
        v.id = job->id;
        v.url = job->url;
        v.name = job->name;
        v.path = job->path;
        v.total = job->total;
        v.threads = job->threads;
        v.state = (State)job->state.load();
        {
            std::lock_guard<std::mutex> g(job->errM);
            v.error = job->error;
        }
        v.addedAt = job->addedAt;
        v.downloaded = job->downloaded.load();
        if (v.state == State::Installing) {
            v.total = 100;
            v.downloaded = v.downloaded / 100;
        }
        {
            std::lock_guard<std::mutex> g(job->sampleM);
            if (v.state == State::Running) {
                if (job->lastSampleMs == 0) {
                    job->lastSampleMs = now;
                    job->lastSampleBytes = v.downloaded;
                    job->speedBps = 0;
                } else {
                    uint64_t dms = now - job->lastSampleMs;
                    if (dms >= 300) {
                        uint64_t dBytes = v.downloaded >= job->lastSampleBytes
                                              ? v.downloaded - job->lastSampleBytes
                                              : 0;
                        job->speedBps = (double)dBytes * 1000.0 / (double)dms;
                        job->lastSampleMs = now;
                        job->lastSampleBytes = v.downloaded;
                    }
                }
            } else {
                job->speedBps = 0;
                job->lastSampleMs = 0;
                job->lastSampleBytes = v.downloaded;
            }
            v.speedBps = job->speedBps;
        }
        if (v.speedBps > 1.0 && v.total > v.downloaded)
            v.etaSec = (uint64_t)((v.total - v.downloaded) / v.speedBps);
        else
            v.etaSec = 0;
        int aw = job->activeWorkers.load();
        v.workers.resize(aw > 0 ? (size_t)std::min<int>(aw, job->threads) : 0);
        {
            std::lock_guard<std::mutex> g(job->segM);
            int n = 0;
            for (int w = 0; w < MAX_WORKERS && n < aw; w++) {
                uint64_t tot = job->workerSegTotal[w].load();
                uint64_t done = job->workerBytes[w].load();
                if (tot == 0 && done == 0) continue;
                WorkerView wv;
                wv.active = done > 0;
                wv.segTotal = tot;
                wv.segDone = std::min(done, tot);
                v.workers[(size_t)n++] = wv;
            }
            v.workers.resize((size_t)n);
        }
        out.push_back(v);
    }
    // newest first
    std::sort(out.begin(), out.end(),
              [](const JobView& a, const JobView& b) { return a.addedAt > b.addedAt; });
    return out;
}

bool Downloader::get(uint64_t id, JobView& out) {
    for (auto& v : list())
        if (v.id == id) {
            out = v;
            return true;
        }
    return false;
}

} // namespace dl
