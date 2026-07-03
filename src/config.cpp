#include "ingestion/config.hpp"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <stdexcept>

namespace ingestion {
namespace {

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::vector<std::string> read_string_list(const YAML::Node& node) {
    std::vector<std::string> values;
    if (!node) {
        return values;
    }
    for (const auto& item : node) {
        values.push_back(item.as<std::string>());
    }
    return values;
}

} // namespace

IngestionConfig load_config(const std::filesystem::path& config_path) {
    YAML::Node root;
    try {
        root = YAML::LoadFile(config_path.string());
    } catch (const YAML::Exception& ex) {
        throw std::runtime_error("Cannot load config '" + config_path.string() + "': " + ex.what());
    }

    IngestionConfig config;

    const auto app = root["app"];
    if (app) {
        if (app["name"]) {
            config.app_name = app["name"].as<std::string>();
        }
        if (app["timezone"]) {
            config.timezone = app["timezone"].as<std::string>();
        }
    }

    const auto catalog = root["catalog"];
    if (catalog) {
        if (catalog["vendor"]) {
            config.base_catalog.vendor = catalog["vendor"].as<std::string>();
        }
        if (catalog["network_domain"]) {
            config.base_catalog.network_domain = catalog["network_domain"].as<std::string>();
        }
        if (catalog["root_input_dir"]) {
            config.input_dir = catalog["root_input_dir"].as<std::string>();
        }
        if (catalog["root_extracted_dir"]) {
            config.extracted_dir = catalog["root_extracted_dir"].as<std::string>();
        }
        if (catalog["root_loaded_dir"]) {
            config.loaded_dir = catalog["root_loaded_dir"].as<std::string>();
        }
        if (catalog["root_failed_dir"]) {
            config.failed_dir = catalog["root_failed_dir"].as<std::string>();
        }
        if (catalog["root_skipped_dir"]) {
            config.skipped_dir = catalog["root_skipped_dir"].as<std::string>();
        }
        if (catalog["root_archive_dir"]) {
            config.archive_dir = catalog["root_archive_dir"].as<std::string>();
        }
        if (catalog["recursive_scan"]) {
            config.recursive_scan = catalog["recursive_scan"].as<bool>();
        }
        if (catalog["allowed_extensions"]) {
            config.allowed_extensions = read_string_list(catalog["allowed_extensions"]);
        }
        if (catalog["object_rules"]) {
            config.object_rules.clear();
            for (const auto& item : catalog["object_rules"]) {
                ObjectRule rule;
                rule.name = item["name"] ? item["name"].as<std::string>() : "";
                rule.pattern = item["pattern"] ? item["pattern"].as<std::string>() : "*";
                rule.network_element = item["network_element"] ? item["network_element"].as<std::string>() : "Unknown";
                rule.object_type = item["object_type"] ? item["object_type"].as<std::string>() : "Unknown";
                config.object_rules.push_back(rule);
            }
        }
    }

    const auto processing = root["processing"];
    if (processing) {
        if (processing["state_dir"]) {
            config.state_dir = processing["state_dir"].as<std::string>();
        }
        if (processing["registry_file"]) {
            config.registry_file = processing["registry_file"].as<std::string>();
        } else {
            config.registry_file = config.state_dir / "registry.tsv";
        }
        if (processing["retry_failed_extract"]) {
            config.retry_failed_extract = processing["retry_failed_extract"].as<bool>();
        }
    }

    const auto registry = root["registry"];
    if (registry) {
        if (registry["backend"]) {
            config.registry_backend = lower(registry["backend"].as<std::string>());
        }
        if (registry["table"]) {
            config.registry_table = registry["table"].as<std::string>();
        }
        if (registry["manage_indexes_on_bulk_load"]) {
            config.manage_indexes_on_bulk_load = registry["manage_indexes_on_bulk_load"].as<bool>();
        }
        if (registry["bulk_load_indexes"]) {
            config.bulk_load_indexes = read_string_list(registry["bulk_load_indexes"]);
        }
        if (registry["bulk_load_begin_sql"]) {
            config.bulk_load_begin_sql = read_string_list(registry["bulk_load_begin_sql"]);
        }
        if (registry["bulk_load_end_sql"]) {
            config.bulk_load_end_sql = read_string_list(registry["bulk_load_end_sql"]);
        }
    }

    const auto database = root["database"];
    if (database) {
        if (database["type"]) {
            config.database_type = lower(database["type"].as<std::string>());
        }
        if (database["host"]) {
            config.database_host = database["host"].as<std::string>();
        }
        if (database["port"]) {
            config.database_port = database["port"].as<int>();
        }
        if (database["dbname"]) {
            config.database_name = database["dbname"].as<std::string>();
        }
        if (database["database"]) {
            config.database_name = database["database"].as<std::string>();
        }
        if (database["schema"]) {
            config.database_schema = database["schema"].as<std::string>();
        }
        if (database["user"]) {
            config.database_username = database["user"].as<std::string>();
        }
        if (database["password_env"]) {
            config.database_password_env = database["password_env"].as<std::string>();
        }
        if (database["password"]) {
            config.database_password = database["password"].as<std::string>();
        } else if (!config.database_password_env.empty()) {
            const char* password = std::getenv(config.database_password_env.c_str());
            if (password != nullptr) {
                config.database_password = password;
            }
        }
        if (database["connect_string"]) {
            config.database_connect_string = database["connect_string"].as<std::string>();
        }
        if (database["odbc_connection_string"]) {
            config.database_odbc_connection_string = database["odbc_connection_string"].as<std::string>();
        }
    }

    if (config.database_type == "postgresql") {
        config.database_type = "postgres";
    } else if (config.database_type == "sqlserver" || config.database_type == "ms_sql" || config.database_type == "mssqlserver") {
        config.database_type = "mssql";
    }

    const auto logging = root["logging"];
    if (logging) {
        const auto local_daily = logging["local_daily"];
        if (local_daily && local_daily["roots"]) {
            const auto roots = local_daily["roots"];
            if (roots["app"]) {
                config.log_paths.app_root = roots["app"].as<std::string>();
            }
            if (roots["errors"]) {
                config.log_paths.error_root = roots["errors"].as<std::string>();
            }
            if (roots["md5"]) {
                config.log_paths.md5_root = roots["md5"].as<std::string>();
            }
        }

        const auto global_monthly = logging["global_monthly"];
        if (global_monthly && global_monthly["roots"]) {
            const auto roots = global_monthly["roots"];
            if (roots["app"]) {
                config.log_paths.global_app_root = roots["app"].as<std::string>();
            }
            if (roots["errors"]) {
                config.log_paths.global_error_root = roots["errors"].as<std::string>();
            }
            if (roots["md5"]) {
                config.log_paths.global_md5_root = roots["md5"].as<std::string>();
            }
        }
    }

    const auto retention = root["retention"];
    if (retention) {
        if (retention["days"]) {
            config.retention_days = retention["days"].as<int>();
        }
        if (retention["delete_input_archives"]) {
            config.delete_input_archives_on_retention = retention["delete_input_archives"].as<bool>();
        }
    }

    if (config.object_rules.empty()) {
        config.object_rules = {
            {"MSC_VLR_LAC_SUBSCRIBERS", "MSC_VLR_LAC_Subscribers_CSV_*.zip", "MSC_VLR", "LAC_Subscribers"},
            {"MSC_VLR_SUBSCRIBERS", "MSC_VLR_Subscribers_CSV_*.zip", "MSC_VLR", "Subscribers"},
            {"MSC_OSH_VLR_LAC_SUBSCRIBERS", "MSC_OSH_VLR_LAC_Subscribers_*.zip", "MSC_OSH_VLR", "LAC_Subscribers"},
            {"MSC_OSH_VLR_SUBSCRIBERS", "MSC_OSH_VLR_Subscribers_*.zip", "MSC_OSH_VLR", "Subscribers"},
            {"UNKNOWN", "*", "Unknown", "Unknown"}
        };
    }

    for (auto& extension : config.allowed_extensions) {
        extension = lower(extension);
    }

    return config;
}

} // namespace ingestion
