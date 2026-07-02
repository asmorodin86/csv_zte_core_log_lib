#pragma once

#include "models.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace ingestion {

struct ObjectRule {
    std::string name;
    std::string pattern;
    std::string network_element;
    std::string object_type;
};

struct IngestionConfig {
    std::string app_name = "zte_core_file_ingestion";
    std::string timezone = "UTC";

    CatalogContext base_catalog{"ZTE", "Core", "Unknown", "Unknown"};
    LogPaths log_paths;
    std::filesystem::path input_dir = "./data/incoming/ZTE/Core";
    std::filesystem::path extracted_dir = "./data/extracted";
    std::filesystem::path loaded_dir = "./data/loaded";
    std::filesystem::path failed_dir = "./data/failed";
    std::filesystem::path skipped_dir = "./data/skipped";
    std::filesystem::path archive_dir = "./data/archive";
    std::filesystem::path state_dir = "./state";
    std::filesystem::path registry_file = "./state/registry.tsv";

    bool recursive_scan = true;
    bool retry_failed_extract = true;
    bool delete_input_archives_on_retention = false;
    int retention_days = 90;

    std::vector<std::string> allowed_extensions{".zip"};
    std::vector<ObjectRule> object_rules;
};

IngestionConfig load_config(const std::filesystem::path& config_path);

} // namespace ingestion
