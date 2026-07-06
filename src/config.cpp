#include "ingestion/config.hpp"

#include <yaml-cpp/yaml.h>

#ifdef INGESTION_WITH_START_CONFIGURATION
#include <StartConfiguration/StartConfiguration.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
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

std::string upper(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::toupper(ch));
    });
    return value;
}

std::filesystem::path resolve_config_path(const std::filesystem::path& config_path, const std::filesystem::path& value) {
    if (value.empty() || value.is_absolute()) {
        return value;
    }
    return config_path.parent_path() / value;
}

std::filesystem::path getenv_path(const std::string& name) {
    if (name.empty()) {
        return {};
    }
    const char* value = std::getenv(name.c_str());
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path{};
}

ObjectRule object_rule_from_template(const std::string& file_template) {
    const auto normalized = lower(file_template);
    ObjectRule rule;
    rule.name = upper(file_template);
    rule.pattern = normalized + "*.zip";

    if (normalized.find("osh_vlr") != std::string::npos) {
        rule.network_element = "MSC_OSH_VLR";
    } else if (normalized.find("vlr") != std::string::npos) {
        rule.network_element = "MSC_VLR";
    } else {
        rule.network_element = "Unknown";
    }

    if (normalized.find("lac") != std::string::npos) {
        rule.object_type = "LAC_Subscribers";
    } else if (normalized.find("subscribers") != std::string::npos) {
        rule.object_type = "Subscribers";
    } else {
        rule.object_type = "Unknown";
    }

    return rule;
}

#ifdef INGESTION_WITH_START_CONFIGURATION
void apply_common_database_config(IngestionConfig& config, const start_configuration::IDatabaseConfig& database_config) {
    config.database_type = lower(database_config.databaseType());
    if (config.database_type == "sqlserver") {
        config.database_type = "mssql";
    }
    config.registry_backend = config.database_type;
    config.database_connect_string = database_config.effectiveDataSource();
    config.database_username = database_config.effectiveUser();
    config.database_password = database_config.effectivePassword();
}

void apply_oracle_config(IngestionConfig& config, const std::filesystem::path& path) {
    start_configuration::OracleConfig db;
    std::string error;
    if (!start_configuration::OracleConfig::loadFromFile(path.string(), db, &error)) {
        throw std::runtime_error("Cannot load StartConfiguration Oracle config '" + path.string() + "': " + error);
    }
    const auto errors = db.validate();
    if (!errors.empty()) {
        throw std::runtime_error("Invalid StartConfiguration Oracle config '" + path.string() + "': " + errors.front());
    }

    apply_common_database_config(config, db);
    config.app_name = db.meta.app_name;
    config.timezone = db.session.time_zone;
    config.database_password_env = db.auth.password_env;
    config.database_schema = db.session.current_schema;
}

void apply_postgres_config(IngestionConfig& config, const std::filesystem::path& path) {
    start_configuration::PostgresConfig db;
    std::string error;
    if (!start_configuration::PostgresConfig::loadFromFile(path.string(), db, &error)) {
        throw std::runtime_error("Cannot load StartConfiguration PostgreSQL config '" + path.string() + "': " + error);
    }
    const auto errors = db.validate();
    if (!errors.empty()) {
        throw std::runtime_error("Invalid StartConfiguration PostgreSQL config '" + path.string() + "': " + errors.front());
    }

    apply_common_database_config(config, db);
    config.app_name = db.meta.app_name;
    config.database_host = db.postgres.host;
    config.database_port = db.postgres.port;
    config.database_name = db.postgres.database;
    config.database_password_env = db.auth.password_env;
    config.database_schema = db.session.search_path;
    config.timezone = db.session.time_zone;
    if (!db.postgres.connection_string.empty()) {
        config.database_connect_string = db.postgres.connection_string;
    } else {
        config.database_connect_string.clear();
    }
}

void apply_greenplum_config(IngestionConfig& config, const std::filesystem::path& path) {
    start_configuration::GreenplumConfig db;
    std::string error;
    if (!start_configuration::GreenplumConfig::loadFromFile(path.string(), db, &error)) {
        throw std::runtime_error("Cannot load StartConfiguration GreenPlum config '" + path.string() + "': " + error);
    }
    const auto errors = db.validate();
    if (!errors.empty()) {
        throw std::runtime_error("Invalid StartConfiguration GreenPlum config '" + path.string() + "': " + errors.front());
    }

    apply_common_database_config(config, db);
    config.app_name = db.meta.app_name;
    config.database_host = db.greenplum.coordinator_host;
    config.database_port = db.greenplum.port;
    config.database_name = db.greenplum.database;
    config.database_password_env = db.auth.password_env;
    config.database_schema = db.session.search_path;
    config.timezone = db.session.time_zone;
    if (!db.greenplum.connection_string.empty()) {
        config.database_connect_string = db.greenplum.connection_string;
    } else {
        config.database_connect_string.clear();
    }
}

void apply_sqlserver_config(IngestionConfig& config, const std::filesystem::path& path) {
    start_configuration::SqlServerConfig db;
    std::string error;
    if (!start_configuration::SqlServerConfig::loadFromFile(path.string(), db, &error)) {
        throw std::runtime_error("Cannot load StartConfiguration SQL Server config '" + path.string() + "': " + error);
    }
    const auto errors = db.validate();
    if (!errors.empty()) {
        throw std::runtime_error("Invalid StartConfiguration SQL Server config '" + path.string() + "': " + errors.front());
    }

    apply_common_database_config(config, db);
    config.database_type = "mssql";
    config.registry_backend = "mssql";
    config.app_name = db.meta.app_name;
    config.database_host = db.sqlserver.server;
    config.database_port = db.sqlserver.port;
    config.database_name = db.sqlserver.database;
    config.database_password_env = db.auth.password_env;
    config.database_schema = config.database_schema.empty() ? "dbo" : config.database_schema;
    if (!db.sqlserver.connection_string.empty()) {
        config.database_odbc_connection_string = db.sqlserver.connection_string;
    } else {
        config.database_connect_string.clear();
        config.database_odbc_connection_string.clear();
    }
}

void apply_start_configuration(IngestionConfig& config, const std::filesystem::path& config_path) {
    if (!config.start_configuration_enabled) {
        return;
    }

    auto config_dir = resolve_config_path(config_path, config.start_configuration_config_dir);
    if (config_dir.empty()) {
        config_dir = getenv_path(config.start_configuration_config_dir_env);
    }
    if (config_dir.empty()) {
        throw std::runtime_error("start_configuration is enabled, but config_dir is empty and env '" + config.start_configuration_config_dir_env + "' is not set");
    }

    start_configuration::ExportDirProperties dir_properties((config_dir / "ExportDirProperties.json").string());
    const auto group_dirs = dir_properties.getGroupDirs(config.start_configuration_group);
    config.input_dir = group_dirs.exportDir;
    config.extracted_dir = group_dirs.extractDir;
    config.archive_dir = std::filesystem::path(group_dirs.base) / "Archive";
    config.loaded_dir = std::filesystem::path(group_dirs.base) / "Loaded";
    config.failed_dir = std::filesystem::path(group_dirs.base) / "Failed";
    config.skipped_dir = std::filesystem::path(group_dirs.base) / "Skipped";
    config.state_dir = std::filesystem::path(group_dirs.base) / "State";
    config.registry_file = config.state_dir / "registry.tsv";

    start_configuration::ExportFilesProperties file_properties((config_dir / "ExportFilesProperties.json").string(), group_dirs.exportDir);
    config.object_rules.clear();
    for (const auto& file_template : file_properties.getTemplates()) {
        config.object_rules.push_back(object_rule_from_template(file_template));
    }
    config.allowed_extensions = {".zip"};

    const auto db_type = lower(config.start_configuration_database);
    auto db_path = !config.start_configuration_database_config.empty()
        ? resolve_config_path(config_path, config.start_configuration_database_config)
        : config_dir / (db_type == "mssql" || db_type == "sqlserver" ? "sqlserver.conf" : db_type + ".conf");
    if (!config.start_configuration_database_config.empty()
        && config.start_configuration_database_config.is_relative()
        && !std::filesystem::exists(db_path)) {
        db_path = config_dir / config.start_configuration_database_config;
    }

    if (db_type == "oracle" || db_type == "oci") {
        apply_oracle_config(config, db_path);
    } else if (db_type == "postgres" || db_type == "postgresql") {
        apply_postgres_config(config, db_path);
    } else if (db_type == "greenplum") {
        apply_greenplum_config(config, db_path);
    } else if (db_type == "mssql" || db_type == "sqlserver") {
        apply_sqlserver_config(config, db_path);
    } else {
        throw std::runtime_error("Unsupported start_configuration.database: " + config.start_configuration_database);
    }
}
#else
void apply_start_configuration(IngestionConfig& config, const std::filesystem::path&) {
    if (config.start_configuration_enabled) {
        throw std::runtime_error("start_configuration is enabled, but the library was built without INGESTION_WITH_START_CONFIGURATION=ON");
    }
}
#endif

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

    const auto start_configuration = root["start_configuration"];
    if (start_configuration) {
        if (start_configuration["enabled"]) {
            config.start_configuration_enabled = start_configuration["enabled"].as<bool>();
        }
        if (start_configuration["config_dir"]) {
            config.start_configuration_config_dir = start_configuration["config_dir"].as<std::string>();
        }
        if (start_configuration["config_dir_env"]) {
            config.start_configuration_config_dir_env = start_configuration["config_dir_env"].as<std::string>();
        }
        if (start_configuration["group"]) {
            config.start_configuration_group = start_configuration["group"].as<std::string>();
        }
        if (start_configuration["database"]) {
            config.start_configuration_database = lower(start_configuration["database"].as<std::string>());
        }
        if (start_configuration["database_config"]) {
            config.start_configuration_database_config = start_configuration["database_config"].as<std::string>();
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

    apply_start_configuration(config, config_path);

    for (auto& extension : config.allowed_extensions) {
        extension = lower(extension);
    }

    return config;
}

} // namespace ingestion
