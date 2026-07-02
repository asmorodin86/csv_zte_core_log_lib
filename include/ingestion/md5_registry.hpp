#pragma once

#include "models.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ingestion {

class Md5Registry {
public:
    virtual ~Md5Registry() = default;

    virtual bool exists_success(
        const std::string& source_name,
        const CatalogContext& catalog,
        const std::string& md5
    ) = 0;

    virtual void insert_in_progress(const Md5RegistryRecord& record) = 0;
    virtual void update_success(const Md5RegistryRecord& record) = 0;
    virtual void update_failed(const Md5RegistryRecord& record, const std::string& error_message) = 0;

    virtual std::optional<Md5RegistryRecord> find_latest(
        const std::string& source_name,
        const CatalogContext& catalog,
        const std::string& md5
    ) = 0;

    virtual std::vector<Md5RegistryRecord> list_by_status(
        const std::string& source_name,
        const CatalogContext& catalog,
        const std::string& status
    ) = 0;

    virtual std::vector<Md5RegistryRecord> list_pending(
        const std::string& source_name,
        const CatalogContext& catalog
    ) = 0;
};

} // namespace ingestion
