#pragma once

#include "state_registry.hpp"

namespace ingestion {

class PostgresStateRegistry final : public IStateRegistry {
public:
    explicit PostgresStateRegistry(IngestionConfig config);
    ~PostgresStateRegistry() override;

    std::vector<RegistryRecord> load() const override;
    void save(const std::vector<RegistryRecord>& records) const override;

    std::optional<RegistryRecord> find_by_id(const std::string& id) const override;
    std::optional<RegistryRecord> find_by_path(const std::filesystem::path& path) const override;
    void upsert(const RegistryRecord& record) const override;
    std::vector<RegistryRecord> list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const override;

    void begin_bulk_load() const override;
    void end_bulk_load() const override;

private:
    struct Impl;
    Impl* impl_;
};

} // namespace ingestion
