#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <filesystem>
#include <string>
#include <vector>

namespace ingestion {

struct CatalogContext {
    std::string vendor;
    std::string network_domain;
    std::string network_element;
    std::string object_type;
};

struct LogPaths {
    std::filesystem::path app_root = "./logs/app";
    std::filesystem::path error_root = "./logs/errors";
    std::filesystem::path md5_root = "./logs/md5";
    std::filesystem::path global_app_root = "./logs/global/app";
    std::filesystem::path global_error_root = "./logs/global/errors";
    std::filesystem::path global_md5_root = "./logs/global/md5";
};

struct FileMeta {
    std::string file_name;
    std::string file_path;
    std::string source_name;
    std::uintmax_t file_size_bytes{};
    std::string md5;
    std::string batch_id;
    CatalogContext catalog;
};

struct ErrorInfo {
    std::string error_code;
    std::string error_message;
    std::string stage;
    std::optional<std::string> stack_trace;
};

struct Md5RegistryRecord {
    std::string md5;
    std::string file_name;
    std::string file_path;
    std::string source_name;
    std::uintmax_t file_size_bytes{};
    std::string batch_id;
    std::string status;
    std::string skip_reason;
    std::size_t rows_loaded{};
    CatalogContext catalog;
};

enum class ProcessingStatus {
    Unknown,
    ArchiveDiscovered,
    ArchiveExtracting,
    ArchiveExtracted,
    ArchiveExtractFailed,
    CsvPending,
    CsvProcessing,
    CsvLoaded,
    CsvFailed,
    CsvSkipped
};

struct CsvFile {
    std::string csv_id;
    std::string archive_id;
    std::filesystem::path path;
    std::string file_name;
    std::uintmax_t file_size_bytes{};
    std::string source_name;
    std::string batch_id;
    ProcessingStatus status = ProcessingStatus::Unknown;
    CatalogContext catalog;
    std::string message;
};

struct PrepareResult {
    std::size_t archives_discovered{};
    std::size_t archives_extracted{};
    std::size_t archives_skipped{};
    std::size_t archives_failed{};
    std::vector<CsvFile> pending_csv;
};

std::string to_string(ProcessingStatus status);
ProcessingStatus processing_status_from_string(const std::string& value);
bool is_pending_csv_status(ProcessingStatus status);

} // namespace ingestion
