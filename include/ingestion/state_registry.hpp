#pragma once

#include "config.hpp"
#include "models.hpp"

#include <filesystem>
#include <memory>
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

class IStateRegistry {
public:
    virtual ~IStateRegistry() = default;

    virtual std::vector<RegistryRecord> load() const = 0;
    virtual void save(const std::vector<RegistryRecord>& records) const = 0;

    virtual std::optional<RegistryRecord> find_by_id(const std::string& id) const = 0;
    virtual std::optional<RegistryRecord> find_by_path(const std::filesystem::path& path) const = 0;
    virtual void upsert(const RegistryRecord& record) const = 0;
    virtual std::vector<RegistryRecord> list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const = 0;

    virtual void begin_bulk_load() const {}
    virtual void end_bulk_load() const {}
};

class StateRegistry final : public IStateRegistry {
public:
    explicit StateRegistry(std::filesystem::path path);

    std::vector<RegistryRecord> load() const override;
    void save(const std::vector<RegistryRecord>& records) const override;

    std::optional<RegistryRecord> find_by_id(const std::string& id) const override;
    std::optional<RegistryRecord> find_by_path(const std::filesystem::path& path) const override;
    void upsert(const RegistryRecord& record) const override;
    std::vector<RegistryRecord> list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const override;

private:
    std::filesystem::path path_;
};

CsvFile to_csv_file(const RegistryRecord& record);
std::unique_ptr<IStateRegistry> make_state_registry(const IngestionConfig& config);

} // namespace ingestion
