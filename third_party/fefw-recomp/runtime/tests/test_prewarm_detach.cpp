// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_framework.h"

#include <windows.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/nvn_backend.h"
#include "../src/gfx/nvn/nvn_pipeline.h"

NXTEST_GROUP(prewarm_detach)

namespace gpu = nxrt::nvn::be::gpu;

namespace {
void configure(const char* keys) {
    nxrt::config_set("nvn", "pipeline_keys", keys);
    nxrt::config_set("nvn", "prewarm", "1");
    nxrt::config_set("nvn", "prewarm_threads", "2");
    nxrt::config_set("nvn", "prewarm_boot", "0");
    nxrt::config_set("nvn", "gpl", "0");
    nxrt::config_set("nvn", "compute_prewarm", "0");
}
}

NXTEST_CHILD(prewarm_exit_active) {
    if (argc != 2) return 91;
    configure(argv[0]);
    nxrt::gfx::DeviceDesc dd;
    dd.headless = 1;
    dd.validation = 0;
    std::string error;
    auto dev = nxrt::gfx::Device::create(dd, &error);
    if (!dev) {
        std::fprintf(stderr, "teardown test device: %s\n", error.c_str());
        return 92;
    }
    nxrt::nvn::BackendDesc bd;
    bd.device = dev.get();
    bd.register_entry_points = false;
    if (!nxrt::nvn::install_backend(bd)) return 93;
    gpu::prewarm_init();
    gpu::prewarm_shutdown();
    gpu::prewarm_init();
    if (std::string(argv[1]) == "worker") {
        std::thread([] { std::exit(0); }).join();
    }
    std::exit(0);
}

NXTEST(active_workers_survive_crt_exit_on_main_and_worker_threads) {
    char exe[4096];
    REQUIRE(GetModuleFileNameA(nullptr, exe, sizeof exe) != 0);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("nxrt_detach_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(stamp));
    REQUIRE(std::filesystem::create_directory(dir));
    const auto keys = dir / "pipeline_keys.bin";
    for (const char* mode : {"main", "worker"}) {
        std::string cmd = std::string("\"") + exe + "\" --child prewarm_exit_active \"" + keys.string() + "\" " + mode;
        std::vector<char> args(cmd.begin(), cmd.end());
        args.push_back('\0');
        STARTUPINFOA si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessA(exe, args.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.string().c_str(), &si, &pi)) {
            CHECK_MSG(false, "could not start teardown child");
            continue;
        }
        const DWORD wait = WaitForSingleObject(pi.hProcess, 10000);
        CHECK_EQ(wait, WAIT_OBJECT_0);
        if (wait != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 99);
        DWORD code = 99;
        CHECK(GetExitCodeProcess(pi.hProcess, &code));
        CHECK_EQ(code, 0u);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    std::filesystem::remove_all(dir);
}
