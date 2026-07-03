#include "ingestion/oracle_state_registry.hpp"

#include <stdexcept>

#ifdef INGESTION_WITH_ORACLE_OCI

#include <oci.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <deque>
#include <filesystem>
#include <optional>
#include <sstream>
#include <stdexcept>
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
            throw std::runtime_error("Unsafe Oracle identifier for " + label + ": " + value);
        }
    }
    return value;
}

std::string registry_table_name(const IngestionConfig& config) {
    const auto table = validate_identifier(config.registry_table, "oracle table");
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

template <std::size_t N>
std::string from_buffer(const std::array<char, N>& buffer) {
    return std::string(buffer.data());
}

} // namespace

struct OracleStateRegistry::Impl {
    explicit Impl(IngestionConfig cfg)
        : config(std::move(cfg)),
          table(registry_table_name(config)) {
        if (config.database_username.empty()) {
            throw std::runtime_error("Oracle username is empty");
        }
        if (config.database_password.empty()) {
            throw std::runtime_error("Oracle password is empty; set database.password or password_env");
        }
        if (config.database_connect_string.empty()) {
            throw std::runtime_error("Oracle connect_string is empty");
        }

        check(OCIEnvCreate(&env, OCI_THREADED, nullptr, nullptr, nullptr, nullptr, 0, nullptr), "OCIEnvCreate");
        allocate(env, OCI_HTYPE_ERROR, reinterpret_cast<void**>(&err), "OCI error handle");
        allocate(env, OCI_HTYPE_SERVER, reinterpret_cast<void**>(&server), "OCI server handle");
        allocate(env, OCI_HTYPE_SVCCTX, reinterpret_cast<void**>(&svc), "OCI service context handle");
        allocate(env, OCI_HTYPE_SESSION, reinterpret_cast<void**>(&session), "OCI session handle");

        check(OCIServerAttach(
                  server,
                  err,
                  reinterpret_cast<const OraText*>(config.database_connect_string.c_str()),
                  static_cast<sb4>(config.database_connect_string.size()),
                  OCI_DEFAULT),
              "OCIServerAttach");

        check(OCIAttrSet(svc, OCI_HTYPE_SVCCTX, server, 0, OCI_ATTR_SERVER, err), "OCIAttrSet server");
        check(OCIAttrSet(
                  session,
                  OCI_HTYPE_SESSION,
                  const_cast<char*>(config.database_username.c_str()),
                  static_cast<ub4>(config.database_username.size()),
                  OCI_ATTR_USERNAME,
                  err),
              "OCIAttrSet username");
        check(OCIAttrSet(
                  session,
                  OCI_HTYPE_SESSION,
                  const_cast<char*>(config.database_password.c_str()),
                  static_cast<ub4>(config.database_password.size()),
                  OCI_ATTR_PASSWORD,
                  err),
              "OCIAttrSet password");

        check(OCISessionBegin(svc, err, session, OCI_CRED_RDBMS, OCI_DEFAULT), "OCISessionBegin");
        session_started = true;
        check(OCIAttrSet(svc, OCI_HTYPE_SVCCTX, session, 0, OCI_ATTR_SESSION, err), "OCIAttrSet session");
    }

    ~Impl() {
        if (session_started) {
            OCISessionEnd(svc, err, session, OCI_DEFAULT);
        }
        if (server != nullptr) {
            OCIServerDetach(server, err, OCI_DEFAULT);
        }
        free_handle(session, OCI_HTYPE_SESSION);
        free_handle(svc, OCI_HTYPE_SVCCTX);
        free_handle(server, OCI_HTYPE_SERVER);
        free_handle(err, OCI_HTYPE_ERROR);
        free_handle(env, OCI_HTYPE_ENV);
    }

    IngestionConfig config;
    std::string table;
    OCIEnv* env = nullptr;
    OCIError* err = nullptr;
    OCIServer* server = nullptr;
    OCISvcCtx* svc = nullptr;
    OCISession* session = nullptr;
    bool session_started = false;
    mutable std::deque<std::string> bind_values;

    void check(sword status, const std::string& action) const {
        if (status == OCI_SUCCESS || status == OCI_SUCCESS_WITH_INFO || status == OCI_NO_DATA) {
            return;
        }

        std::array<char, 2048> buffer{};
        sb4 error_code = 0;
        if (err != nullptr) {
            OCIErrorGet(err, 1, nullptr, &error_code, reinterpret_cast<OraText*>(buffer.data()), buffer.size(), OCI_HTYPE_ERROR);
        }

        std::ostringstream message;
        message << action << " failed";
        if (error_code != 0 || buffer[0] != '\0') {
            message << ": ORA-" << error_code << " " << buffer.data();
        }
        throw std::runtime_error(message.str());
    }

    static void allocate(const void* parent, ub4 type, void** out, const std::string& label) {
        const auto status = OCIHandleAlloc(parent, out, type, 0, nullptr);
        if (status != OCI_SUCCESS) {
            throw std::runtime_error("Cannot allocate " + label);
        }
    }

    static void free_handle(void* handle, ub4 type) {
        if (handle != nullptr) {
            OCIHandleFree(handle, type);
        }
    }

    OCIStmt* prepare(const std::string& sql) const {
        OCIStmt* stmt = nullptr;
        allocate(env, OCI_HTYPE_STMT, reinterpret_cast<void**>(&stmt), "OCI statement");
        check(OCIStmtPrepare(
                  stmt,
                  err,
                  reinterpret_cast<const OraText*>(sql.c_str()),
                  static_cast<ub4>(sql.size()),
                  OCI_NTV_SYNTAX,
                  OCI_DEFAULT),
              "OCIStmtPrepare");
        return stmt;
    }

    void execute_sql(const std::string& sql) const {
        OCIStmt* stmt = prepare(sql);
        check(OCIStmtExecute(svc, stmt, err, 1, 0, nullptr, nullptr, OCI_DEFAULT), "OCIStmtExecute");
        OCIHandleFree(stmt, OCI_HTYPE_STMT);
    }

    void commit() const {
        check(OCITransCommit(svc, err, OCI_DEFAULT), "OCITransCommit");
    }

    void bind_text(OCIStmt* stmt, const std::string& name, const std::string& value) const {
        bind_values.push_back(value);
        auto& stored = bind_values.back();
        OCIBind* bind = nullptr;
        check(OCIBindByName(
                  stmt,
                  &bind,
                  err,
                  reinterpret_cast<const OraText*>(name.c_str()),
                  static_cast<sb4>(name.size()),
                  stored.data(),
                  static_cast<sb4>(stored.size() + 1),
                  SQLT_STR,
                  nullptr,
                  nullptr,
                  nullptr,
                  0,
                  nullptr,
                  OCI_DEFAULT),
              "OCIBindByName " + name);
    }

    template <typename T>
    static std::string number_string(T value) {
        return std::to_string(static_cast<unsigned long long>(value));
    }

    void bind_record(OCIStmt* stmt, const RegistryRecord& record) const {
        bind_text(stmt, ":record_kind", kind_to_string(record.kind));
        bind_text(stmt, ":file_id", record.id);
        bind_text(stmt, ":parent_file_id", record.parent_id);
        bind_text(stmt, ":status", to_string(record.status));
        bind_text(stmt, ":vendor", record.catalog.vendor);
        bind_text(stmt, ":network_domain", record.catalog.network_domain);
        bind_text(stmt, ":network_element", record.catalog.network_element);
        bind_text(stmt, ":object_type", record.catalog.object_type);
        bind_text(stmt, ":source_name", record.source_name);
        bind_text(stmt, ":batch_id", record.batch_id);
        bind_text(stmt, ":file_name", record.file_name);
        bind_text(stmt, ":file_path", record.file_path.string());
        bind_text(stmt, ":extracted_dir", record.extracted_dir.string());
        bind_text(stmt, ":file_size_bytes", number_string(record.file_size_bytes));
        bind_text(stmt, ":modified_token", record.modified_token);
        bind_text(stmt, ":rows_loaded", number_string(record.rows_loaded));
        bind_text(stmt, ":created_at", record.created_at.empty() ? "1970-01-01T00:00:00Z" : record.created_at);
        bind_text(stmt, ":updated_at", record.updated_at.empty() ? "1970-01-01T00:00:00Z" : record.updated_at);
        bind_text(stmt, ":message", record.message);
    }

    std::string select_sql(const std::string& where_clause) const {
        return
            "SELECT RECORD_KIND, FILE_ID, NVL(PARENT_FILE_ID, ''), STATUS, "
            "VENDOR, NETWORK_DOMAIN, NETWORK_ELEMENT, OBJECT_TYPE, "
            "SOURCE_NAME, NVL(BATCH_ID, ''), FILE_NAME, FILE_PATH, NVL(EXTRACTED_DIR, ''), "
            "TO_CHAR(FILE_SIZE_BYTES), NVL(MODIFIED_TOKEN, ''), TO_CHAR(NVL(ROWS_LOADED, 0)), "
            "TO_CHAR(CREATED_AT, 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
            "TO_CHAR(UPDATED_AT, 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
            "NVL(DBMS_LOB.SUBSTR(MESSAGE, 4000, 1), '') "
            "FROM " + table + " " + where_clause + " ORDER BY ID";
    }

    std::vector<RegistryRecord> query_records(const std::string& sql, const std::vector<std::pair<std::string, std::string>>& binds = {}) const {
        OCIStmt* stmt = prepare(sql);
        bind_values.clear();
        for (const auto& bind : binds) {
            bind_text(stmt, bind.first, bind.second);
        }

        std::array<std::array<char, 4096>, 19> columns{};
        std::array<OCIDefine*, 19> defines{};
        for (ub4 i = 0; i < columns.size(); ++i) {
            check(OCIDefineByPos(
                      stmt,
                      &defines[i],
                      err,
                      i + 1,
                      columns[i].data(),
                      static_cast<sb4>(columns[i].size()),
                      SQLT_STR,
                      nullptr,
                      nullptr,
                      nullptr,
                      OCI_DEFAULT),
                  "OCIDefineByPos");
        }

        check(OCIStmtExecute(svc, stmt, err, 0, 0, nullptr, nullptr, OCI_DEFAULT), "OCIStmtExecute query");

        std::vector<RegistryRecord> records;
        while (true) {
            const auto status = OCIStmtFetch2(stmt, err, 1, OCI_FETCH_NEXT, 0, OCI_DEFAULT);
            if (status == OCI_NO_DATA) {
                break;
            }
            check(status, "OCIStmtFetch2");

            RegistryRecord record;
            record.kind = kind_from_string(from_buffer(columns[0]));
            record.id = from_buffer(columns[1]);
            record.parent_id = from_buffer(columns[2]);
            record.status = processing_status_from_string(from_buffer(columns[3]));
            record.catalog.vendor = from_buffer(columns[4]);
            record.catalog.network_domain = from_buffer(columns[5]);
            record.catalog.network_element = from_buffer(columns[6]);
            record.catalog.object_type = from_buffer(columns[7]);
            record.source_name = from_buffer(columns[8]);
            record.batch_id = from_buffer(columns[9]);
            record.file_name = from_buffer(columns[10]);
            record.file_path = from_buffer(columns[11]);
            record.extracted_dir = from_buffer(columns[12]);
            record.file_size_bytes = static_cast<std::uintmax_t>(std::stoull(from_buffer(columns[13])));
            record.modified_token = from_buffer(columns[14]);
            record.rows_loaded = static_cast<std::size_t>(std::stoull(from_buffer(columns[15])));
            record.created_at = from_buffer(columns[16]);
            record.updated_at = from_buffer(columns[17]);
            record.message = from_buffer(columns[18]);
            records.push_back(std::move(record));
        }

        OCIHandleFree(stmt, OCI_HTYPE_STMT);
        return records;
    }

    void upsert_record(const RegistryRecord& record) const {
        const std::string sql =
            "MERGE INTO " + table + " t "
            "USING (SELECT :file_id FILE_ID FROM dual) s "
            "ON (t.FILE_ID = s.FILE_ID) "
            "WHEN MATCHED THEN UPDATE SET "
            "RECORD_KIND=:record_kind, PARENT_FILE_ID=:parent_file_id, STATUS=:status, "
            "VENDOR=:vendor, NETWORK_DOMAIN=:network_domain, NETWORK_ELEMENT=:network_element, OBJECT_TYPE=:object_type, "
            "SOURCE_NAME=:source_name, BATCH_ID=:batch_id, FILE_NAME=:file_name, FILE_PATH=:file_path, EXTRACTED_DIR=:extracted_dir, "
            "FILE_SIZE_BYTES=TO_NUMBER(:file_size_bytes), MODIFIED_TOKEN=:modified_token, ROWS_LOADED=TO_NUMBER(:rows_loaded), "
            "UPDATED_AT=TO_TIMESTAMP(:updated_at, 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), MESSAGE=:message "
            "WHEN NOT MATCHED THEN INSERT ("
            "RECORD_KIND, FILE_ID, PARENT_FILE_ID, STATUS, VENDOR, NETWORK_DOMAIN, NETWORK_ELEMENT, OBJECT_TYPE, "
            "SOURCE_NAME, BATCH_ID, FILE_NAME, FILE_PATH, EXTRACTED_DIR, FILE_SIZE_BYTES, MODIFIED_TOKEN, ROWS_LOADED, CREATED_AT, UPDATED_AT, MESSAGE"
            ") VALUES ("
            ":record_kind, :file_id, :parent_file_id, :status, :vendor, :network_domain, :network_element, :object_type, "
            ":source_name, :batch_id, :file_name, :file_path, :extracted_dir, TO_NUMBER(:file_size_bytes), :modified_token, TO_NUMBER(:rows_loaded), "
            "TO_TIMESTAMP(:created_at, 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), TO_TIMESTAMP(:updated_at, 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), :message"
            ")";

        OCIStmt* stmt = prepare(sql);
        bind_values.clear();
        bind_record(stmt, record);
        check(OCIStmtExecute(svc, stmt, err, 1, 0, nullptr, nullptr, OCI_DEFAULT), "OCIStmtExecute upsert");
        OCIHandleFree(stmt, OCI_HTYPE_STMT);
        commit();
    }
};

OracleStateRegistry::OracleStateRegistry(IngestionConfig config)
    : impl_(new Impl(std::move(config))) {}

OracleStateRegistry::~OracleStateRegistry() {
    delete impl_;
}

std::vector<RegistryRecord> OracleStateRegistry::load() const {
    return impl_->query_records(impl_->select_sql(""));
}

void OracleStateRegistry::save(const std::vector<RegistryRecord>& records) const {
    for (const auto& record : records) {
        impl_->upsert_record(record);
    }
}

std::optional<RegistryRecord> OracleStateRegistry::find_by_id(const std::string& id) const {
    auto records = impl_->query_records(impl_->select_sql("WHERE FILE_ID = :file_id"), {{":file_id", id}});
    if (records.empty()) {
        return std::nullopt;
    }
    return records.front();
}

std::optional<RegistryRecord> OracleStateRegistry::find_by_path(const std::filesystem::path& path) const {
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec).string();
    auto records = impl_->query_records(
        impl_->select_sql("WHERE (FILE_PATH = :file_path OR FILE_NAME = :file_name) AND ROWNUM = 1"),
        {{":file_path", absolute}, {":file_name", path.filename().string()}});
    if (records.empty()) {
        return std::nullopt;
    }
    return records.front();
}

void OracleStateRegistry::upsert(const RegistryRecord& record) const {
    impl_->upsert_record(record);
}

std::vector<RegistryRecord> OracleStateRegistry::list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const {
    return impl_->query_records(
        impl_->select_sql("WHERE RECORD_KIND = 'CSV' AND STATUS IN (" + quote_status_list(statuses) + ")"));
}

void OracleStateRegistry::begin_bulk_load() const {
    if (!impl_->config.manage_indexes_on_bulk_load) {
        return;
    }

    if (!impl_->config.bulk_load_begin_sql.empty()) {
        for (const auto& sql : impl_->config.bulk_load_begin_sql) {
            impl_->execute_sql(sql);
        }
        return;
    }

    impl_->execute_sql("ALTER SESSION SET SKIP_UNUSABLE_INDEXES=TRUE");
    for (const auto& index_name : impl_->config.bulk_load_indexes) {
        impl_->execute_sql("ALTER INDEX " + validate_identifier(index_name, "bulk load index") + " UNUSABLE");
    }
}

void OracleStateRegistry::end_bulk_load() const {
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
        impl_->execute_sql("ALTER INDEX " + validate_identifier(index_name, "bulk load index") + " REBUILD");
    }
}

} // namespace ingestion

#else

namespace ingestion {

OracleStateRegistry::OracleStateRegistry(IngestionConfig) : impl_(nullptr) {
    throw std::runtime_error("OracleStateRegistry requires INGESTION_WITH_ORACLE_OCI=ON");
}

OracleStateRegistry::~OracleStateRegistry() = default;

std::vector<RegistryRecord> OracleStateRegistry::load() const { return {}; }
void OracleStateRegistry::save(const std::vector<RegistryRecord>&) const {}
std::optional<RegistryRecord> OracleStateRegistry::find_by_id(const std::string&) const { return std::nullopt; }
std::optional<RegistryRecord> OracleStateRegistry::find_by_path(const std::filesystem::path&) const { return std::nullopt; }
void OracleStateRegistry::upsert(const RegistryRecord&) const {}
std::vector<RegistryRecord> OracleStateRegistry::list_csv_by_statuses(const std::vector<ProcessingStatus>&) const { return {}; }
void OracleStateRegistry::begin_bulk_load() const {}
void OracleStateRegistry::end_bulk_load() const {}

} // namespace ingestion

#endif
