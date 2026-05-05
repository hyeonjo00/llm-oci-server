// server/logger.h
#pragma once
#include <iostream>
#include <mutex>
#include <string>

namespace llm_runtime {
namespace detail {

// One process-wide logger mutex for C++17 header-only use.
inline std::mutex g_log_mutex;

inline void log_write(const char * level, const std::string & msg) {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    std::cerr << '[' << level << "] " << msg << '\n';
}

} // namespace detail
} // namespace llm_runtime

// Public macros keep call sites compact.
// Usage:
//   LOG_INFO("[req=" + std::to_string(req_id) + "] generate start");
//   LOG_INFO("[pool] checkout index=" + std::to_string(i) + " req=" + std::to_string(req_id));

#define LOG_INFO(msg)  ::llm_runtime::detail::log_write("INFO", (msg))
#define LOG_WARN(msg)  ::llm_runtime::detail::log_write("WARN", (msg))
#define LOG_ERROR(msg) ::llm_runtime::detail::log_write("ERROR", (msg))
