#include "ingestion/catalog_path_resolver.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace ingestion {
namespace {

std::string catalog_base(const CatalogContext& catalog) {
    return catalog.vendor + "/" + catalog.network_domain + "/" + catalog.network_element + "/" + catalog.object_type;
}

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

std::string today_ymd() {
    return format_utc("%Y-%m-%d");
}

std::string current_year() {
    return format_utc("%Y");
}

std::string current_month() {
    return format_utc("%m");
}

std::string current_day() {
    return format_utc("%d");
}

std::string current_ym() {
    return format_utc("%Y-%m");
}

} // namespace

std::string CatalogPathResolver::app_log_path(const CatalogContext& catalog) {
    return "./logs/app/" + catalog_base(catalog) + "/" + current_year() + "/" + current_month() + "/" + current_day() + "/app-" + today_ymd() + ".log";
}

std::string CatalogPathResolver::error_log_path(const CatalogContext& catalog) {
    return "./logs/errors/" + catalog_base(catalog) + "/" + current_year() + "/" + current_month() + "/" + current_day() + "/errors-" + today_ymd() + ".log";
}

std::string CatalogPathResolver::md5_log_path(const CatalogContext& catalog) {
    return "./logs/md5/" + catalog_base(catalog) + "/" + current_year() + "/" + current_month() + "/" + current_day() + "/md5-" + today_ymd() + ".log";
}

std::string CatalogPathResolver::global_app_log_path() {
    return "./logs/global/app/" + current_year() + "/" + current_month() + "/global-app-" + current_ym() + ".log";
}

std::string CatalogPathResolver::global_error_log_path() {
    return "./logs/global/errors/" + current_year() + "/" + current_month() + "/global-errors-" + current_ym() + ".log";
}

std::string CatalogPathResolver::global_md5_log_path() {
    return "./logs/global/md5/" + current_year() + "/" + current_month() + "/global-md5-" + current_ym() + ".log";
}

} // namespace ingestion
