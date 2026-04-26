#include "config.h"
#include "tg_client.h"
#include "web_server.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <sys/stat.h>

using namespace plusbot;

static volatile std::sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

int main(int argc, char** argv) {
    std::printf("=== plusbot starting ===\n");

    // POSIX signals
    std::signal(SIGINT,  on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);

    // Working directories for SQLite config and TDLib state
    ::mkdir("/opt/plusbot/data",        0700);
    ::mkdir("/opt/plusbot/data/tdlib",  0700);

    // --- Config ---
    Config& c = config();
    if (!c.load("/opt/plusbot/data/config.db")) {
        std::fprintf(stderr, "FATAL: cannot open config.db\n");
        return 1;
    }

    // First-run defaults.
    // Telegram API credentials (api_id / api_hash / phone) are NOT seeded
    // here on purpose — get them at https://my.telegram.org and enter
    // them through the "Authorization" tab of the web panel after first launch.
    if (c.web_pass.empty()) {
        c.web_pass = "admin";
        c.save_all();
        std::printf("[cfg] default web pass 'admin' — change it in the web panel!\n");
    }

    if (c.api_id == 0 || c.api_hash.empty()) {
        std::printf("[cfg] Telegram credentials not set.\n");
        std::printf("[cfg] Open http://<host>:%d in your browser, log in with admin/admin,\n", c.web_port);
        std::printf("[cfg] go to the \"Authorization\" tab and enter your api_id / api_hash / phone.\n");
    }

    // --- TDLib client ---
    tg().start();

    // --- Web panel ---
    web().start(c.web_port);

    std::printf("=== plusbot started. Web: http://0.0.0.0:%d ===\n", c.web_port);

    // Main loop: wait for shutdown signal
    while (!g_stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    std::printf("\n=== plusbot stopping ===\n");
    tg().stop();
    web().stop();
    std::printf("=== plusbot stopped ===\n");
    return 0;
}
