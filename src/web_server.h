#pragma once

#include <string>
#include <thread>
#include <atomic>

namespace plusbot {

class WebServer {
public:
    WebServer();
    ~WebServer();

    void start(int port);
    void stop();

private:
    void run(int port);

    std::thread thread_;
    std::atomic<bool> running_{false};
    void* impl_ = nullptr;   // прячем httplib::Server за void* чтобы не тянуть хедер
};

WebServer& web();

} // namespace plusbot
