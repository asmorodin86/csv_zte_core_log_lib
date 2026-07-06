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

    bool start_configuration_enabled = false;
    std::filesystem::path start_configuration_config_dir;
    std::string start_configuration_config_dir_env = "VLR_START_CONFIGURATION_DIR";
    std::string start_configuration_group = "CN";
    std::string start_configuration_database = "oracle";
    std::filesystem::path start_configuration_database_config;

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

    std::string registry_backend = "file";
    std::string database_type = "oracle";
    std::string database_host = "127.0.0.1";
    int database_port = 0;
    std::string database_name;
    std::string database_schema;
    std::string database_username;
    std::string database_password;
    std::string database_password_env = "DB_PASSWORD";
    std::string database_connect_string;
    std::string database_odbc_connection_string;
    std::string registry_table = "ZTE_CORE_INGESTION_REGISTRY";
    bool manage_indexes_on_bulk_load = false;
    std::vector<std::string> bulk_load_indexes;
    std::vector<std::string> bulk_load_begin_sql;
    std::vector<std::string> bulk_load_end_sql;

    bool recursive_scan = true;
    bool retry_failed_extract = true;
    bool delete_input_archives_on_retention = false;
    int retention_days = 90;

    std::vector<std::string> allowed_extensions{".zip"};
    std::vector<ObjectRule> object_rules;
};

IngestionConfig load_config(const std::filesystem::path& config_path);

} // namespace ingestion
