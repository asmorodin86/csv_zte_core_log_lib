#pragma once

#include "config.hpp"
#include "models.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ingestion {

enum class RegistryKind {
    Archive,
    Csv
};

struct RegistryRecord {
    RegistryKind kind = RegistryKind::Archive;
    std::string id;
    std::string parent_id;
    ProcessingStatus status = ProcessingStatus::Unknown;
    CatalogContext catalog;
    std::string source_name;
    std::string batch_id;
    std::string file_name;
    std::filesystem::path file_path;
    std::filesystem::path extracted_dir;
    std::uintmax_t file_size_bytes{};
    std::string modified_token;
    std::size_t rows_loaded{};
    std::string created_at;
    std::string updated_at;
    std::string message;
};

class StateRegistry {
public:
    explicit StateRegistry(std::filesystem::path path);

    std::vector<RegistryRecord> load() const;
    void save(const std::vector<RegistryRecord>& records) const;

    std::optional<RegistryRecord> find_by_id(const std::string& id) const;
    std::optional<RegistryRecord> find_by_path(const std::filesystem::path& path) const;
    void upsert(const RegistryRecord& record) const;
    std::vector<RegistryRecord> list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const;

private:
    std::filesystem::path path_;
};

CsvFile to_csv_file(const RegistryRecord& record);

} // namespace ingestion
