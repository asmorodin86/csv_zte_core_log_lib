#include "ingestion/state_registry.hpp"
#include "ingestion/oracle_state_registry.hpp"
#include "ingestion/postgres_state_registry.hpp"
#include "ingestion/odbc_state_registry.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace ingestion {
namespace {

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

constexpr const char* kHeader =
    "kind\tid\tparent_id\tstatus\tvendor\tnetwork_domain\tnetwork_element\tobject_type\tsource_name\tbatch_id\tfile_name\tfile_path\textracted_dir\tfile_size_bytes\tmodified_token\trows_loaded\tcreated_at\tupdated_at\tmessage";

std::string kind_to_string(RegistryKind kind) {
    return kind == RegistryKind::Csv ? "CSV" : "ARCHIVE";
}

RegistryKind kind_from_string(const std::string& value) {
    return value == "CSV" ? RegistryKind::Csv : RegistryKind::Archive;
}

std::string escape_field(const std::string& value) {
    std::string output;
    output.reserve(value.size());
    for (const char ch : value) {
        switch (ch) {
        case '\\':
            output += "\\\\";
            break;
        case '\t':
            output += "\\t";
            break;
        case '\n':
            output += "\\n";
            break;
        case '\r':
            output += "\\r";
            break;
        default:
            output.push_back(ch);
            break;
        }
    }
    return output;
}

std::string unescape_field(const std::string& value) {
    std::string output;
    output.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 >= value.size()) {
            output.push_back(value[i]);
            continue;
        }

        const char next = value[++i];
        if (next == 't') {
            output.push_back('\t');
        } else if (next == 'n') {
            output.push_back('\n');
        } else if (next == 'r') {
            output.push_back('\r');
        } else {
            output.push_back(next);
        }
    }
    return output;
}

std::vector<std::string> split_tab(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    std::stringstream input(line);
    while (std::getline(input, field, '\t')) {
        fields.push_back(unescape_field(field));
    }
    if (!line.empty() && line.back() == '\t') {
        fields.emplace_back();
    }
    return fields;
}

std::string serialize(const RegistryRecord& record) {
    std::ostringstream output;
    output
        << escape_field(kind_to_string(record.kind)) << '\t'
        << escape_field(record.id) << '\t'
        << escape_field(record.parent_id) << '\t'
        << escape_field(to_string(record.status)) << '\t'
        << escape_field(record.catalog.vendor) << '\t'
        << escape_field(record.catalog.network_domain) << '\t'
        << escape_field(record.catalog.network_element) << '\t'
        << escape_field(record.catalog.object_type) << '\t'
        << escape_field(record.source_name) << '\t'
        << escape_field(record.batch_id) << '\t'
        << escape_field(record.file_name) << '\t'
        << escape_field(record.file_path.string()) << '\t'
        << escape_field(record.extracted_dir.string()) << '\t'
        << record.file_size_bytes << '\t'
        << escape_field(record.modified_token) << '\t'
        << record.rows_loaded << '\t'
        << escape_field(record.created_at) << '\t'
        << escape_field(record.updated_at) << '\t'
        << escape_field(record.message);
    return output.str();
}

RegistryRecord parse(const std::string& line) {
    const auto fields = split_tab(line);
    if (fields.size() < 19) {
        throw std::runtime_error("Invalid registry row: " + line);
    }

    RegistryRecord record;
    record.kind = kind_from_string(fields[0]);
    record.id = fields[1];
    record.parent_id = fields[2];
    record.status = processing_status_from_string(fields[3]);
    record.catalog.vendor = fields[4];
    record.catalog.network_domain = fields[5];
    record.catalog.network_element = fields[6];
    record.catalog.object_type = fields[7];
    record.source_name = fields[8];
    record.batch_id = fields[9];
    record.file_name = fields[10];
    record.file_path = fields[11];
    record.extracted_dir = fields[12];
    record.file_size_bytes = static_cast<std::uintmax_t>(std::stoull(fields[13]));
    record.modified_token = fields[14];
    record.rows_loaded = static_cast<std::size_t>(std::stoull(fields[15]));
    record.created_at = fields[16];
    record.updated_at = fields[17];
    record.message = fields[18];
    return record;
}

} // namespace

StateRegistry::StateRegistry(std::filesystem::path path)
    : path_(std::move(path)) {}

std::vector<RegistryRecord> StateRegistry::load() const {
    std::vector<RegistryRecord> records;
    std::ifstream input(path_);
    if (!input) {
        return records;
    }

    std::string line;
    bool first = true;
    while (std::getline(input, line)) {
        if (line.empty()) {
            continue;
        }
        if (first && line == kHeader) {
            first = false;
            continue;
        }
        first = false;
        records.push_back(parse(line));
    }

    return records;
}

void StateRegistry::save(const std::vector<RegistryRecord>& records) const {
    const auto parent = path_.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent);
    }

    std::ofstream output(path_, std::ios::trunc);
    if (!output) {
        throw std::runtime_error("Cannot write registry: " + path_.string());
    }

    output << kHeader << '\n';
    for (const auto& record : records) {
        output << serialize(record) << '\n';
    }
}

std::optional<RegistryRecord> StateRegistry::find_by_id(const std::string& id) const {
    for (const auto& record : load()) {
        if (record.id == id) {
            return record;
        }
    }
    return std::nullopt;
}

std::optional<RegistryRecord> StateRegistry::find_by_path(const std::filesystem::path& path) const {
    std::error_code ec;
    const auto requested = std::filesystem::absolute(path, ec).string();
    for (const auto& record : load()) {
        if (record.file_path.string() == requested || record.file_path == path || record.file_name == path.filename().string()) {
            return record;
        }
    }
    return std::nullopt;
}

void StateRegistry::upsert(const RegistryRecord& record) const {
    auto records = load();
    const auto it = std::find_if(records.begin(), records.end(), [&](const RegistryRecord& item) {
        return item.id == record.id;
    });
    if (it == records.end()) {
        records.push_back(record);
    } else {
        *it = record;
    }
    save(records);
}

std::vector<RegistryRecord> StateRegistry::list_csv_by_statuses(const std::vector<ProcessingStatus>& statuses) const {
    std::vector<RegistryRecord> result;
    for (const auto& record : load()) {
        if (record.kind != RegistryKind::Csv) {
            continue;
        }
        if (std::find(statuses.begin(), statuses.end(), record.status) != statuses.end()) {
            result.push_back(record);
        }
    }
    return result;
}

CsvFile to_csv_file(const RegistryRecord& record) {
    CsvFile csv;
    csv.csv_id = record.id;
    csv.archive_id = record.parent_id;
    csv.path = record.file_path;
    csv.file_name = record.file_name;
    csv.file_size_bytes = record.file_size_bytes;
    csv.source_name = record.source_name;
    csv.batch_id = record.batch_id;
    csv.status = record.status;
    csv.catalog = record.catalog;
    csv.message = record.message;
    return csv;
}

std::unique_ptr<IStateRegistry> make_state_registry(const IngestionConfig& config) {
    const auto backend = lower(config.registry_backend);
    if (backend == "oracle" || backend == "oci") {
#ifdef INGESTION_WITH_ORACLE_OCI
        return std::make_unique<OracleStateRegistry>(config);
#else
        throw std::runtime_error("Oracle registry backend requested, but the library was built without INGESTION_WITH_ORACLE_OCI=ON");
#endif
    }
    if (backend == "postgres" || backend == "postgresql" || backend == "greenplum") {
#ifdef INGESTION_WITH_POSTGRES_LIBPQ
        return std::make_unique<PostgresStateRegistry>(config);
#else
        throw std::runtime_error("PostgreSQL/GreenPlum registry backend requested, but the library was built without INGESTION_WITH_POSTGRES_LIBPQ=ON");
#endif
    }
    if (backend == "mssql" || backend == "sqlserver" || backend == "ms_sql" || backend == "mssqlserver") {
#ifdef INGESTION_WITH_ODBC
        return std::make_unique<OdbcStateRegistry>(config);
#else
        throw std::runtime_error("MS SQL Server registry backend requested, but the library was built without INGESTION_WITH_ODBC=ON");
#endif
    }

    return std::make_unique<StateRegistry>(config.registry_file);
}

} // namespace ingestion
