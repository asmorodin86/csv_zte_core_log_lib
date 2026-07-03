#include "ingestion/odbc_state_registry.hpp"

#include <stdexcept>

#ifdef INGESTION_WITH_ODBC

#include <sql.h>
#include <sqlext.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace ingestion {
namespace {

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
            throw std::runtime_error("Unsafe SQL Server identifier for " + label + ": " + value);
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

std::string connection_string(const IngestionConfig& config) {
    if (!config.database_odbc_connection_string.empty()) {
        return config.database_odbc_connection_string;
    }
    if (!config.database_connect_string.empty()) {
        return config.database_connect_string;
    }

    std::ostringstream output;
    output << "Driver={ODBC Driver 18 for SQL Server};";
    output << "Server=" << config.database_host;
    if (config.database_port > 0) {
        output << "," << config.database_port;
    }
    output << ";Database=" << config.database_name << ";";
    output << "UID=" << config.database_username << ";";
    output << "PWD=" << config.database_password << ";";
    output << "TrustServerCertificate=yes;";
    return output.str();
}

} // namespace

struct OdbcStateRegistry::Impl {
    explicit Impl(IngestionConfig cfg)
        : config(std::move(cfg)),
          table(registry_table_name(config)) {
        check(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env), SQL_HANDLE_ENV, env, "SQLAllocHandle ENV");
        check(SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0), SQL_HANDLE_ENV, env, "SQLSetEnvAttr");
        check(SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc), SQL_HANDLE_ENV, env, "SQLAllocHandle DBC");

        const auto conn = connection_string(config);
        SQLCHAR out_conn[2048]{};
        SQLSMALLINT out_len = 0;
        check(
            SQLDriverConnect(
                dbc,
                nullptr,
                reinterpret_cast<SQLCHAR*>(const_cast<char*>(conn.c_str())),
                SQL_NTS,
                out_conn,
                sizeof(out_conn),
                &out_len,
                SQL_DRIVER_NOPROMPT),
            SQL_HANDLE_DBC,
            dbc,
            "SQLDriverConnect");
    }

    ~Impl() {
        if (dbc != SQL_NULL_HDBC) {
            SQLDisconnect(dbc);
            SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        }
        if (env != SQL_NULL_HENV) {
            SQLFreeHandle(SQL_HANDLE_ENV, env);
        }
    }

    IngestionConfig config;
    std::string table;
    SQLHENV env = SQL_NULL_HENV;
    SQLHDBC dbc = SQL_NULL_HDBC;

    void check(SQLRETURN rc, SQLSMALLINT handle_type, SQLHANDLE handle, const std::string& action) const {
        if (SQL_SUCCEEDED(rc) || rc == SQL_NO_DATA) {
            return;
        }

        SQLCHAR state[6]{};
        SQLCHAR text[1024]{};
        SQLINTEGER native = 0;
        SQLSMALLINT len = 0;
        SQLGetDiagRec(handle_type, handle, 1, state, &native, text, sizeof(text), &len);

        std::ostringstream message;
        message << action << " failed";
        if (state[0] != '\0' || text[0] != '\0') {
            message << ": [" << reinterpret_cast<const char*>(state) << "] " << reinterpret_cast<const char*>(text);
        }
        throw std::runtime_error(message.str());
    }

    SQLHSTMT allocate_stmt() const {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        check(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt), SQL_HANDLE_DBC, dbc, "SQLAllocHandle STMT");
        return stmt;
    }

    SQLLEN execute_params(const std::string& sql, const std::vector<std::string>& params) const {
        SQLHSTMT stmt = allocate_stmt();
        try {
            check(
                SQLPrepare(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql.c_str())), SQL_NTS),
                SQL_HANDLE_STMT,
                stmt,
                "SQLPrepare");

            std::vector<SQLLEN> indicators(params.size(), SQL_NTS);
            for (std::size_t i = 0; i < params.size(); ++i) {
                check(
                    SQLBindParameter(
                        stmt,
                        static_cast<SQLUSMALLINT>(i + 1),
                        SQL_PARAM_INPUT,
                        SQL_C_CHAR,
                        SQL_VARCHAR,
                        static_cast<SQLULEN>(std::max<std::size_t>(params[i].size(), 1)),
                        0,
                        const_cast<char*>(params[i].c_str()),
                        0,
                        &indicators[i]),
                    SQL_HANDLE_STMT,
                    stmt,
                    "SQLBindParameter");
            }

            check(SQLExecute(stmt), SQL_HANDLE_STMT, stmt, "SQLExecute");
            SQLLEN row_count = 0;
            SQLRowCount(stmt, &row_count);
            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            return row_count;
        } catch (...) {
            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            throw;
        }
    }

    void execute_sql(const std::string& sql) const {
        SQLHSTMT stmt = allocate_stmt();
        try {
            check(
                SQLExecDirect(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql.c_str())), SQL_NTS),
                SQL_HANDLE_STMT,
                stmt,
                "SQLExecDirect");
            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        } catch (...) {
            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            throw;
        }
    }

    std::string select_sql(const std::string& where_clause) const {
        return
            "SELECT record_kind, file_id, ISNULL(parent_file_id, ''), status, "
            "vendor, network_domain, network_element, object_type, "
            "source_name, ISNULL(batch_id, ''), file_name, file_path, ISNULL(extracted_dir, ''), "
            "CONVERT(varchar(32), file_size_bytes), ISNULL(modified_token, ''), CONVERT(varchar(32), ISNULL(rows_loaded, 0)), "
            "CONVERT(varchar(19), created_at, 126) + 'Z', "
            "CONVERT(varchar(19), updated_at, 126) + 'Z', "
            "ISNULL(message, '') "
            "FROM " + table + " " + where_clause + " ORDER BY id";
    }

    std::string get_data(SQLHSTMT stmt, SQLUSMALLINT column) const {
        std::array<char, 8192> buffer{};
        SQLLEN indicator = 0;
        const auto rc = SQLGetData(stmt, column, SQL_C_CHAR, buffer.data(), buffer.size(), &indicator);
        if (rc == SQL_NO_DATA || indicator == SQL_NULL_DATA) {
            return {};
        }
        check(rc, SQL_HANDLE_STMT, stmt, "SQLGetData");
        return std::string(buffer.data());
    }

    std::vector<RegistryRecord> query_records(const std::string& sql, const std::vector<std::string>& params = {}) const {
        SQLHSTMT stmt = allocate_stmt();
        std::vector<RegistryRecord> records;

        try {
            check(
                SQLPrepare(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql.c_str())), SQL_NTS),
                SQL_HANDLE_STMT,
                stmt,
                "SQLPrepare query");

            std::vector<SQLLEN> indicators(params.size(), SQL_NTS);
            for (std::size_t i = 0; i < params.size(); ++i) {
                check(
                    SQLBindParameter(
                        stmt,
                        static_cast<SQLUSMALLINT>(i + 1),
                        SQL_PARAM_INPUT,
                        SQL_C_CHAR,
                        SQL_VARCHAR,
                        static_cast<SQLULEN>(std::max<std::size_t>(params[i].size(), 1)),
                        0,
                        const_cast<char*>(params[i].c_str()),
                        0,
                        &indicators[i]),
                    SQL_HANDLE_STMT,
                    stmt,
                    "SQLBindParameter query");
            }

            check(SQLExecute(stmt), SQL_HANDLE_STMT, stmt, "SQLExecute query");

            while (true) {
                const auto rc = SQLFetch(stmt);
                if (rc == SQL_NO_DATA) {
                    break;
                }
                check(rc, SQL_HANDLE_STMT, stmt, "SQLFetch");

                RegistryRecord record;
                record.kind = kind_from_string(get_data(stmt, 1));
                record.id = get_data(stmt, 2);
                record.parent_id = get_data(stmt, 3);
                record.status = processing_status_from_string(get_data(stmt, 4));
                record.catalog.vendor = get_data(stmt, 5);
                record.catalog.network_domain = get_data(stmt, 6);
                record.catalog.network_element = get_data(stmt, 7);
                record.catalog.object_type = get_data(stmt, 8);
                record.source_name = get_data(stmt, 9);
                record.batch_id = get_data(stmt, 10);
                record.file_name = get_data(stmt, 11);
                record.file_path = get_data(stmt, 12);
                record.extracted_dir = get_data(stmt, 13);
                record.file_size_bytes = static_cast<std::uintmax_t>(std::stoull(get_data(stmt, 14)));
                record.modified_token = get_data(stmt, 15);
                record.rows_loaded = static_cast<std::size_t>(std::stoull(get_data(stmt, 16)));
                record.created_at = get_data(stmt, 17);
                record.updated_at = get_data(stmt, 18);
                record.message = get_data(stmt, 19);
                records.push_back(std::move(record));
            }

            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        } catch (...) {
            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            throw;
        }

        return records;
    }

    void upsert_record(const RegistryRecord& record) const {
        const auto params = record_params(record);
        const std::string update_sql =
            "UPDATE " + table + " SET "
            "record_kind=?, parent_file_id=?, status=?, "
            "vendor=?, network_domain=?, network_element=?, object_type=?, "
            "source_name=?, batch_id=?, file_name=?, file_path=?, extracted_dir=?, "
            "file_size_bytes=CAST(? AS bigint), modified_token=?, rows_loaded=CAST(? AS bigint), "
            "updated_at=CONVERT(datetime2, REPLACE(?, 'Z', ''), 126), message=? "
            "WHERE file_id=?";

        const std::vector<std::string> update_params = {
            params[1], params[2], params[3], params[4], params[5], params[6], params[7], params[8], params[9],
            params[10], params[11], params[12], params[13], params[14], params[15], params[17], params[18], params[0]
        };

        const std::string insert_sql =
            "INSERT INTO " + table + " ("
            "file_id, record_kind, parent_file_id, status, vendor, network_domain, network_element, object_type, "
            "source_name, batch_id, file_name, file_path, extracted_dir, file_size_bytes, modified_token, rows_loaded, created_at, updated_at, message"
            ") VALUES ("
            "?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, CAST(? AS bigint), ?, CAST(? AS bigint), "
            "CONVERT(datetime2, REPLACE(?, 'Z', ''), 126), CONVERT(datetime2, REPLACE(?, 'Z', ''), 126), ?"
            ")";

        check(
            SQLSetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT, reinterpret_cast<SQLPOINTER>(SQL_AUTOCOMMIT_OFF), 0),
            SQL_HANDLE_DBC,
            dbc,
            "SQLSetConnectAttr autocommit off");

        try {
            const auto updated = execute_params(update_sql, update_params);
            if (updated == 0) {
                (void)execute_params(insert_sql, params);
            }
            check(SQLEndTran(SQL_HANDLE_DBC, dbc, SQL_COMMIT), SQL_HANDLE_DBC, dbc, "SQLEndTran commit");
            check(
                SQLSetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT, reinterpret_cast<SQLPOINTER>(SQL_AUTOCOMMIT_ON), 0),
                SQL_HANDLE_DBC,
                dbc,
                "SQLSetConnectAttr autocommit on");
        } catch (...) {
            SQLEndTran(SQL_HANDLE_DBC, dbc, SQL_ROLLBACK);
            SQLSetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT, reinterpret_cast<SQLPOINTER>(SQL_AUTOCOMMIT_ON), 0);
            throw;
        }
    }
};

OdbcStateRegistry::OdbcStateRegistry(IngestionConfig config)
    : impl_(new Impl(std::move(config))) {}

OdbcStateRegistry::~OdbcStateRegistry() {
    delete impl_;
}

std::vector<RegistryRecord> OdbcStateRegistry::load() const {
    return impl_->query_records(impl_->select_sql(""));
}

void OdbcStateRegistry::save(const std::vector<RegistryRecord>& records) const {
    for (const auto& record : records) {
        impl_->upsert_record(record);
    }
}

std::optional<RegistryRecord> OdbcStateRegistry::find_by_id(const std::string& id) const {
    auto records = impl_->query_records(impl_->select_sql("WHERE file_id=?"), {id});
    if (records.empty()) {
        return std::nullopt;
    }
    return records.front();
}

std::optional<RegistryRecord> OdbcStateRegistry::find_by_path(const std::filesystem::path& path) const {
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec).string();
    auto records = impl_->query_records(
        impl_->select_sql("WHERE (file_path=? OR file_name=?)"),
        {absolute, path.filename().string()});
    if (records.empty()) {
        return std::nullopt;
    }
    return records.front();
}

void OdbcStateRegistry::upsert(const RegistryRecord& record) const {
    impl_->upsert_record(record);
}

std::vector<RegistryRecord> OdbcStateRegistry::list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const {
    return impl_->query_records(
        impl_->select_sql("WHERE record_kind='CSV' AND status IN (" + quote_status_list(statuses) + ")"));
}

void OdbcStateRegistry::begin_bulk_load() const {
    if (!impl_->config.manage_indexes_on_bulk_load) {
        return;
    }

    if (!impl_->config.bulk_load_begin_sql.empty()) {
        for (const auto& sql : impl_->config.bulk_load_begin_sql) {
            impl_->execute_sql(sql);
        }
        return;
    }

    for (const auto& index_name : impl_->config.bulk_load_indexes) {
        impl_->execute_sql(
            "ALTER INDEX "
            + validate_identifier(index_name, "bulk load index")
            + " ON "
            + impl_->table
            + " DISABLE");
    }
}

void OdbcStateRegistry::end_bulk_load() const {
    if (!impl_->config.manage_indexes_on_bulk_load) {
        return;
    }

    if (!impl_->config.bulk_load_end_sql.empty()) {
        for (const auto& sql : impl_->config.bulk_load_end_sql) {
            impl_->execute_sql(sql);
        }
        return;
    }

    for (const auto& index_name : impl_->config.bulk_load_indexes) {
        impl_->execute_sql(
            "ALTER INDEX "
            + validate_identifier(index_name, "bulk load index")
            + " ON "
            + impl_->table
            + " REBUILD");
    }
}

} // namespace ingestion

#else

namespace ingestion {

OdbcStateRegistry::OdbcStateRegistry(IngestionConfig) : impl_(nullptr) {
    throw std::runtime_error("OdbcStateRegistry requires INGESTION_WITH_ODBC=ON");
}

OdbcStateRegistry::~OdbcStateRegistry() = default;

std::vector<RegistryRecord> OdbcStateRegistry::load() const { return {}; }
void OdbcStateRegistry::save(const std::vector<RegistryRecord>&) const {}
std::optional<RegistryRecord> OdbcStateRegistry::find_by_id(const std::string&) const { return std::nullopt; }
std::optional<RegistryRecord> OdbcStateRegistry::find_by_path(const std::filesystem::path&) const { return std::nullopt; }
void OdbcStateRegistry::upsert(const RegistryRecord&) const {}
std::vector<RegistryRecord> OdbcStateRegistry::list_csv_by_statuses(const std::vector<ProcessingStatus>&) const { return {}; }
void OdbcStateRegistry::begin_bulk_load() const {}
void OdbcStateRegistry::end_bulk_load() const {}

} // namespace ingestion

#endif
