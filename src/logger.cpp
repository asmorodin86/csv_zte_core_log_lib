#include "ingestion/logger.hpp"
#include "ingestion/catalog_path_resolver.hpp"

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

namespace ingestion {
namespace {

std::mutex g_loggers_mutex;
std::unordered_map<std::string, std::shared_ptr<spdlog::logger>> g_loggers;

std::tm utc_now_tm() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};

#ifdef _WIN32
    gmtime_s(&tm, &time);
#else
    gmtime_r(&time, &tm);
#endif

    return tm;
}

std::string format_utc(const char* format) {
    const auto tm = utc_now_tm();
    std::ostringstream output;
    output << std::put_time(&tm, format);
    return output.str();
}

std::string catalog_base(const CatalogContext& catalog) {
    return catalog.vendor + "/" + catalog.network_domain + "/" + catalog.network_element + "/" + catalog.object_type;
}

std::string daily_path(const std::filesystem::path& root, const CatalogContext& catalog, const std::string& prefix) {
    return (root
        / catalog_base(catalog)
        / format_utc("%Y")
        / format_utc("%m")
        / format_utc("%d")
        / (prefix + "-" + format_utc("%Y-%m-%d") + ".log")).string();
}

std::string monthly_path(const std::filesystem::path& root, const std::string& prefix) {
    return (root
        / format_utc("%Y")
        / format_utc("%m")
        / (prefix + "-" + format_utc("%Y-%m") + ".log")).string();
}

std::string json_escape(const std::string& value) {
    std::string output;
    output.reserve(value.size());

    for (const char ch : value) {
        switch (ch) {
        case '\\':
            output += "\\\\";
            break;
        case '"':
            output += "\\\"";
            break;
        case '\n':
            output += "\\n";
            break;
        case '\r':
            output += "\\r";
            break;
        case '\t':
            output += "\\t";
            break;
        default:
            output.push_back(ch);
            break;
        }
    }

    return output;
}

std::shared_ptr<spdlog::logger> make_or_get(const std::string& name, const std::string& path) {
    std::lock_guard<std::mutex> lock(g_loggers_mutex);

    const auto cache_key = name + "|" + path;
    const auto it = g_loggers.find(cache_key);
    if (it != g_loggers.end()) {
        return it->second;
    }

    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path, true);
    auto logger = std::make_shared<spdlog::logger>(name, sink);
    logger->set_pattern("%Y-%m-%dT%H:%M:%S.%eZ [%l] %v");
    logger->set_level(spdlog::level::debug);

    g_loggers[cache_key] = logger;
    return logger;
}

std::string key(const CatalogContext& catalog) {
    return catalog.vendor + "_" + catalog.network_domain + "_" + catalog.network_element + "_" + catalog.object_type;
}

std::string common_payload(
    const std::string& event,
    const FileMeta& meta,
    const std::string& message
) {
    return spdlog::fmt_lib::format(
        R"({{"event":"{}","vendor":"{}","network_domain":"{}","network_element":"{}","object_type":"{}","source_name":"{}","file_name":"{}","file_path":"{}","md5":"{}","batch_id":"{}","message":"{}"}})",
        json_escape(event),
        json_escape(meta.catalog.vendor),
        json_escape(meta.catalog.network_domain),
        json_escape(meta.catalog.network_element),
        json_escape(meta.catalog.object_type),
        json_escape(meta.source_name),
        json_escape(meta.file_name),
        json_escape(meta.file_path),
        json_escape(meta.md5),
        json_escape(meta.batch_id),
        json_escape(message)
    );
}

} // namespace

Logger::Logger()
    : Logger(LogPaths{}) {}

Logger::Logger(LogPaths paths)
    : paths_(std::move(paths)) {
    global_app_ = make_or_get("global_app", monthly_path(paths_.global_app_root, "global-app"));
    global_error_ = make_or_get("global_error", monthly_path(paths_.global_error_root, "global-errors"));
    global_md5_ = make_or_get("global_md5", monthly_path(paths_.global_md5_root, "global-md5"));
}

std::shared_ptr<spdlog::logger> Logger::get_local_app(const CatalogContext& catalog) {
    return make_or_get("app_" + key(catalog), daily_path(paths_.app_root, catalog, "app"));
}

std::shared_ptr<spdlog::logger> Logger::get_local_error(const CatalogContext& catalog) {
    return make_or_get("err_" + key(catalog), daily_path(paths_.error_root, catalog, "errors"));
}

std::shared_ptr<spdlog::logger> Logger::get_local_md5(const CatalogContext& catalog) {
    return make_or_get("md5_" + key(catalog), daily_path(paths_.md5_root, catalog, "md5"));
}

void Logger::info(const std::string& event, const FileMeta& meta, const std::string& message) {
    const auto payload = common_payload(event, meta, message);
    get_local_app(meta.catalog)->info(payload);
    make_or_get("global_app", monthly_path(paths_.global_app_root, "global-app"))->info(payload);
}

void Logger::warn(const std::string& event, const FileMeta& meta, const std::string& message) {
    const auto payload = common_payload(event, meta, message);
    get_local_app(meta.catalog)->warn(payload);
    make_or_get("global_app", monthly_path(paths_.global_app_root, "global-app"))->warn(payload);
}

void Logger::error(const std::string& event, const FileMeta& meta, const ErrorInfo& error) {
    auto local = get_local_error(meta.catalog);
    const auto payload = spdlog::fmt_lib::format(
        R"({{"event":"{}","vendor":"{}","network_domain":"{}","network_element":"{}","object_type":"{}","source_name":"{}","file_name":"{}","file_path":"{}","md5":"{}","batch_id":"{}","stage":"{}","error_code":"{}","error_message":"{}","stack_trace":"{}"}})",
        json_escape(event),
        json_escape(meta.catalog.vendor),
        json_escape(meta.catalog.network_domain),
        json_escape(meta.catalog.network_element),
        json_escape(meta.catalog.object_type),
        json_escape(meta.source_name),
        json_escape(meta.file_name),
        json_escape(meta.file_path),
        json_escape(meta.md5),
        json_escape(meta.batch_id),
        json_escape(error.stage),
        json_escape(error.error_code),
        json_escape(error.error_message),
        json_escape(error.stack_trace.value_or(""))
    );

    local->error(payload);
    make_or_get("global_error", monthly_path(paths_.global_error_root, "global-errors"))->error(payload);
}

void Logger::md5(const std::string& event, const Md5RegistryRecord& record, const std::string& message) {
    auto local = get_local_md5(record.catalog);
    const auto payload = spdlog::fmt_lib::format(
        R"({{"event":"{}","vendor":"{}","network_domain":"{}","network_element":"{}","object_type":"{}","source_name":"{}","file_name":"{}","file_path":"{}","md5":"{}","batch_id":"{}","status":"{}","skip_reason":"{}","rows_loaded":{},"message":"{}"}})",
        json_escape(event),
        json_escape(record.catalog.vendor),
        json_escape(record.catalog.network_domain),
        json_escape(record.catalog.network_element),
        json_escape(record.catalog.object_type),
        json_escape(record.source_name),
        json_escape(record.file_name),
        json_escape(record.file_path),
        json_escape(record.md5),
        json_escape(record.batch_id),
        json_escape(record.status),
        json_escape(record.skip_reason),
        record.rows_loaded,
        json_escape(message)
    );

    local->info(payload);
    make_or_get("global_md5", monthly_path(paths_.global_md5_root, "global-md5"))->info(payload);
}

} // namespace ingestion
