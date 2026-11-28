// GullDW - PS4 Multi-Thread Downloader
// main.cpp - startup glue: storage, logging, network, web server, SDL2 UI
//
// Flow:
//   1. create /data/pkg and /data/gulldw
//   2. open log file
//   3. resolve console IP (for the web UI hint)
//   4. init HTTP engine (+curl for HTTPS builds), Downloader (scans resume
//      metas + library), embedded web server on :8080
//   5. run the SDL2 UI until the user presses OPTIONS
//   6. stop web server, cancel downloads (resume metas are kept), exit
#include <stdio.h>
#include <string.h>

#include "downloader.hpp"
#include "http_client.hpp"
#include "ime_dialog.hpp"
#include "log.hpp"
#include "net_util.hpp"
#include "ui.hpp"
#include "util.hpp"
#include "webserver.hpp"

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    setvbuf(stdout, nullptr, _IONBF, 0);

    // 1. storage
    if (!util::mkdir_p(dl::PKG_DIR)) {
        // Without /data/pkg we cannot store packages; keep running so the
        // user can at least read the log through the web UI's absence.
        printf("FATAL: cannot create %s\n", dl::PKG_DIR);
    }
    util::mkdir_p(dl::APP_DATA_DIR);

    // 2. logging
    logx::init(std::string(dl::APP_DATA_DIR) + "/gulldw.log");
    LOGI("GullDW 1.00 starting (https support: %s)",
         httpx::https_supported() ? "yes" : "no");

    // 3. network info
    std::string ip = netutil::local_ip();
    LOGI("console IP: %s - web remote: http://%s:8080", ip.c_str(), ip.c_str());

    // 4. engine
    std::string err;
    if (!httpx::init_global(err)) {
        LOGW("%s", err.c_str());
        err.clear();
    }

    dl::Downloader downloader;
    if (!downloader.init(err)) {
        LOGE("downloader init failed: %s", err.c_str());
    }

    web::WebServer webServer;
    if (!webServer.start(&downloader, 8080, err)) {
        LOGE("web server failed: %s", err.c_str());
    }

    ime::init(err); // non-fatal: web UI covers input if IME is unavailable

    // 5. UI (blocks until OPTIONS)
    ui::Ctx ctx;
    ctx.dl = &downloader;
    ctx.ps4Ip = ip;
    ctx.defaultThreads = 8;
    int rc = ui::run(ctx);

    // 6. shutdown (resume metas are persisted by the downloader)
    webServer.stop();
    downloader.shutdown();
    httpx::shutdown_global();
    LOGI("GullDW exited after %d", rc);
    logx::close();
    return rc;
}
