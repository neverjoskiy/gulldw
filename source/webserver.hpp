// GullDW - PS4 Multi-Thread Downloader
// webserver.hpp - embedded HTTP server on port 8080 (web remote control)
#pragma once
#include <time.h>

#include <atomic>
#include <string>
#include <thread>

namespace dl {
class Downloader;
}

namespace web {

class WebServer {
public:
    // Binds 0.0.0.0:port and starts the accept loop thread.
    bool start(dl::Downloader* dlw, int port, std::string& errText);
    void stop();
    int port() const { return port_; }

private:
    void accept_loop();
    void handle_connection(int fd, uint32_t clientAddr);
    void route_get_status(std::string& body);
    void route_add(const std::string& body, std::string& bodyOut);

    dl::Downloader* dl_ = nullptr;
    int listenFd_ = -1;
    int port_ = 8080;
    std::atomic<bool> running_{false};
    std::thread th_;
};

} // namespace web
