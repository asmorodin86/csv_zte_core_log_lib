#include "ingestion/postgres_state_registry.hpp"

#include <stdexcept>

#ifdef INGESTION_WITH_POSTGRES_LIBPQ

#include <libpq-fe.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace ingestion {
namespace {

using PgResultPtr = std::unique_ptr<PGresult, decltype(&PQclear)>;

std::string kind_to_string(RegistryKind kind) {
    return kind == RegistryKind::Csv ? "CSV" : "ARCHIVE";
}

RegistryKind kind_from_string(const std::string& value) {
    return value == "CSV" ? RegistryKind::Csv : RegistryKind::Archive;
}

std::string validate_identifier(const std::string& value, const std::string& label) {
    if (value.empty()) {
        throw std::runtime_error(label + " is empty");
    }

    for (const char ch : value) {
        const auto uch = static_cast<unsigned char>(ch);
        if (!std::isalnum(uch) && ch != '_' && ch != '.') {
            throw std::runtime_error("Unsafe PostgreSQL identifier for " + label + ": " + value);
        }
    }
    return value;
}

std::string registry_table_name(const IngestionConfig& config) {
    const auto table = validate_identifier(config.registry_table, "registry table");
    if (!config.database_schema.empty() && table.find('.') == std::string::npos) {
        return validate_identifier(config.database_schema, "database schema") + "." + table;
    }
    return table;
}

std::string quote_status_list(const std::vector<ProcessingStatus>& statuses) {
    if (statuses.empty()) {
        return "'__NO_STATUS__'";
    }

    std::string result;
    for (const auto status : statuses) {
        if (!result.empty()) {
            result += ",";
        }
        result += "'";
        result += to_string(status);
        result += "'";
    }
    return result;
}

std::string quote_conn_value(const std::string& value) {
    std::string quoted = "'";
    for (const char ch : value) {
        if (ch == '\'' || ch == '\\') {
            quoted.push_back('\\');
        }
        quoted.push_back(ch);
    }
    quoted.push_back('\'');
    return quoted;
}

std::string conn_pair(const std::string& key, const std::string& value) {
    return value.empty() ? "" : key + "=" + quote_conn_value(value) + " ";
}

std::string build_conninfo(const IngestionConfig& config) {
    if (!config.database_connect_string.empty()) {
        return config.database_connect_string;
    }

    std::string conninfo;
    conninfo += conn_pair("host", config.database_host);
    if (config.database_port > 0) {
        conninfo += "port=" + std::to_string(config.database_port) + " ";
    }
    conninfo += conn_pair("dbname", config.database_name);
    conninfo += conn_pair("user", config.database_username);
    conninfo += conn_pair("password", config.database_password);
    return conninfo;
}

template <typename T>
std::string number_string(T value) {
    return std::to_string(static_cast<unsigned long long>(value));
}

std::vector<std::string> record_params(const RegistryRecord& record) {
    return {
        record.id,
        kind_to_string(record.kind),
        record.parent_id,
        to_string(record.status),
        record.catalog.vendor,
        record.catalog.network_domain,
        record.catalog.network_element,
        record.catalog.object_type,
        record.source_name,
        record.batch_id,
        record.file_name,
        record.file_path.string(),
        record.extracted_dir.string(),
        number_string(record.file_size_bytes),
        record.modified_token,
        number_string(record.rows_loaded),
        record.created_at.empty() ? "1970-01-01T00:00:00Z" : record.created_at,
        record.updated_at.empty() ? "1970-01-01T00:00:00Z" : record.updated_at,
        record.message
    };
}

std::string value_at(PGresult* result, int row, int column) {
    if (PQgetisnull(result, row, column)) {
        return {};
    }
    return PQgetvalue(result, row, column);
}

} // namespace

struct PostgresStateRegistry::Impl {
    explicit Impl(IngestionConfig cfg)
        : config(std::move(cfg)),
          table(registry_table_name(config)) {
        connection = PQconnectdb(build_conninfo(config).c_str());
        if (connection == nullptr || PQstatus(connection) != CONNECTION_OK) {
            const std::string error = connection != nullptr ? PQerrorMessage(connection) : "PGconn allocation failed";
            if (connection != nullptr) {
                PQfinish(connection);
                connection = nullptr;
            }
            throw std::runtime_error("PostgreSQL connection failed: " + error);
        }
    }

    ~Impl() {
        if (connection != nullptr) {
            PQfinish(connection);
        }
    }

    IngestionConfig config;
    std::string table;
    PGconn* connection = nullptr;

    PgResultPtr exec_params(const std::string& sql, const std::vector<std::string>& params, ExecStatusType expected) const {
        std::vector<const char*> values;
        values.reserve(params.size());
        for (const auto& value : params) {
            values.push_back(value.c_str());
        }

        PgResultPtr result(
            PQexecParams(
                connection,
                sql.c_str(),
                static_cast<int>(values.size()),
                nullptr,
                values.empty() ? nullptr : values.data(),
                nullptr,
                nullptr,
                0),
            &PQclear);

        if (!result || PQresultStatus(result.get()) != expected) {
            std::ostringstream message;
            message << "PostgreSQL query failed: " << PQerrorMessage(connection) << " SQL: " << sql;
            throw std::runtime_error(message.str());
        }
        return result;
    }

    PgResultPtr exec_query(const std::string& sql, const std::vector<std::string>& params = {}) const {
        return exec_params(sql, params, PGRES_TUPLES_OK);
    }

    void execute_sql(const std::string& sql) const {
        (void)exec_params(sql, {}, PGRES_COMMAND_OK);
    }

    std::string select_sql(const std::string& where_clause) const {
        return
            "SELECT record_kind, file_id, COALESCE(parent_file_id, ''), status, "
            "vendor, network_domain, network_element, object_type, "
            "source_name, COALESCE(batch_id, ''), file_name, file_path, COALESCE(extracted_dir, ''), "
            "file_size_bytes::text, COALESCE(modified_token, ''), COALESCE(rows_loaded, 0)::text, "
            "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
            "to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
            "COALESCE(message, '') "
            "FROM " + table + " " + where_clause + " ORDER BY id";
    }

    std::vector<RegistryRecord> query_records(const std::string& sql, const std::vector<std::string>& params = {}) const {
        auto result = exec_query(sql, params);
        std::vector<RegistryRecord> records;
        records.reserve(static_cast<std::size_t>(PQntuples(result.get())));

        for (int row = 0; row < PQntuples(result.get()); ++row) {
            RegistryRecord record;
            record.kind = kind_from_string(value_at(result.get(), row, 0));
            record.id = value_at(result.get(), row, 1);
            record.parent_id = value_at(result.get(), row, 2);
            record.status = processing_status_from_string(value_at(result.get(), row, 3));
            record.catalog.vendor = value_at(result.get(), row, 4);
            record.catalog.network_domain = value_at(result.get(), row, 5);
            record.catalog.network_element = value_at(result.get(), row, 6);
            record.catalog.object_type = value_at(result.get(), row, 7);
            record.source_name = value_at(result.get(), row, 8);
            record.batch_id = value_at(result.get(), row, 9);
            record.file_name = value_at(result.get(), row, 10);
            record.file_path = value_at(result.get(), row, 11);
            record.extracted_dir = value_at(result.get(), row, 12);
            record.file_size_bytes = static_cast<std::uintmax_t>(std::stoull(value_at(result.get(), row, 13)));
            record.modified_token = value_at(result.get(), row, 14);
            record.rows_loaded = static_cast<std::size_t>(std::stoull(value_at(result.get(), row, 15)));
            record.created_at = value_at(result.get(), row, 16);
            record.updated_at = value_at(result.get(), row, 17);
            record.message = value_at(result.get(), row, 18);
            records.push_back(std::move(record));
        }

        return records;
    }

    void upsert_record(const RegistryRecord& record) const {
        const auto params = record_params(record);
        const std::string update_sql =
            "UPDATE " + table + " SET "
            "record_kind=$2, parent_file_id=$3, status=$4, "
            "vendor=$5, network_domain=$6, network_element=$7, object_type=$8, "
            "source_name=$9, batch_id=$10, file_name=$11, file_path=$12, extracted_dir=$13, "
            "file_size_bytes=$14::bigint, modified_token=$15, rows_loaded=$16::bigint, "
            "updated_at=$18::timestamptz, message=$19 "
            "WHERE file_id=$1";

        const std::string insert_sql =
            "INSERT INTO " + table + " ("
            "file_id, record_kind, parent_file_id, status, vendor, network_domain, network_element, object_type, "
            "source_name, batch_id, file_name, file_path, extracted_dir, file_size_bytes, modified_token, rows_loaded, created_at, updated_at, message"
            ") VALUES ("
            "$1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14::bigint, $15, $16::bigint, $17::timestamptz, $18::timestamptz, $19"
            ")";

        execute_sql("BEGIN");
        try {
            auto update = exec_params(update_sql, params, PGRES_COMMAND_OK);
            const auto changed = PQcmdTuples(update.get());
            if (changed == nullptr || std::string(changed).empty() || std::string(changed) == "0") {
                (void)exec_params(insert_sql, params, PGRES_COMMAND_OK);
            }
            execute_sql("COMMIT");
        } catch (...) {
            try {
                execute_sql("ROLLBACK");
            } catch (...) {
            }
            throw;
        }
    }
};

PostgresStateRegistry::PostgresStateRegistry(IngestionConfig config)
    : impl_(new Impl(std::move(config))) {}

PostgresStateRegistry::~PostgresStateRegistry() {
    delete impl_;
}

std::vector<RegistryRecord> PostgresStateRegistry::load() const {
    return impl_->query_records(impl_->select_sql(""));
}

void PostgresStateRegistry::save(const std::vector<RegistryRecord>& records) const {
    for (const auto& record : records) {
        impl_->upsert_record(record);
    }
}

std::optional<RegistryRecord> PostgresStateRegistry::find_by_id(const std::string& id) const {
    auto records = impl_->query_records(impl_->select_sql("WHERE file_id=$1"), {id});
    if (records.empty()) {
        return std::nullopt;
    }
    return records.front();
}

std::optional<RegistryRecord> PostgresStateRegistry::find_by_path(const std::filesystem::path& path) const {
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec).string();
    auto records = impl_->query_records(
        impl_->select_sql("WHERE (file_path=$1 OR file_name=$2)"),
        {absolute, path.filename().string()});
    if (records.empty()) {
        return std::nullopt;
    }
    return records.front();
}

void PostgresStateRegistry::upsert(const RegistryRecord& record) const {
    impl_->upsert_record(record);
}

std::vector<RegistryRecord> PostgresStateRegistry::list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const {
    return impl_->query_records(
        impl_->select_sql("WHERE record_kind='CSV' AND status IN (" + quote_status_list(statuses) + ")"));
}

void PostgresStateRegistry::begin_bulk_load() const {
    if (!impl_->config.manage_indexes_on_bulk_load) {
        return;
    }
    for (const auto& sql : impl_->config.bulk_load_begin_sql) {
        impl_->execute_sql(sql);
    }
}

void PostgresStateRegistry::end_bulk_load() const {
    if (!impl_->config.manage_indexes_on_bulk_load) {
        return;
    }
    for (const auto& sql : impl_->config.bulk_load_end_sql) {
        impl_->execute_sql(sql);
    }
}

} // namespace ingestion

#else

namespace ingestion {

PostgresStateRegistry::PostgresStateRegistry(IngestionConfig) : impl_(nullptr) {
    throw std::runtime_error("PostgresStateRegistry requires INGESTION_WITH_POSTGRES_LIBPQ=ON");
}

PostgresStateRegistry::~PostgresStateRegistry() = default;

std::vector<RegistryRecord> PostgresStateRegistry::load() const { return {}; }
void PostgresStateRegistry::save(const std::vector<RegistryRecord>&) const {}
std::optional<RegistryRecord> PostgresStateRegistry::find_by_id(const std::string&) const { return std::nullopt; }
std::optional<RegistryRecord> PostgresStateRegistry::find_by_path(const std::filesystem::path&) const { return std::nullopt; }
void PostgresStateRegistry::upsert(const RegistryRecord&) const {}
std::vector<RegistryRecord> PostgresStateRegistry::list_csv_by_statuses(const std::vector<ProcessingStatus>&) const { return {}; }
void PostgresStateRegistry::begin_bulk_load() const {}
void PostgresStateRegistry::end_bulk_load() const {}

} // namespace ingestion

#endif
