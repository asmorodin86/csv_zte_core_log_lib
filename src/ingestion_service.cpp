#include "ingestion/ingestion_service.hpp"
#include "ingestion/state_registry.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace ingestion {
namespace {

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::tm utc_now_tm() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};

#ifdef _WIN32
    gmtime_s(&tm, &time);
#else
    gmtime_r(&time, &tm);
#endif

    return tm;
}

std::string utc_now(const char* format = "%Y-%m-%dT%H:%M:%SZ") {
    const auto tm = utc_now_tm();
    std::ostringstream output;
    output << std::put_time(&tm, format);
    return output.str();
}

std::string date_part(const char* format) {
    return utc_now(format);
}

std::string shell_quote(const std::string& value) {
    std::string quoted = "'";
    for (const char ch : value) {
        if (ch == '\'') {
            quoted += "'\\''";
        } else {
            quoted.push_back(ch);
        }
    }
    quoted += "'";
    return quoted;
}

std::uint64_t fnv1a64(const std::string& value) {
    std::uint64_t hash = 14695981039346656037ull;
    for (const unsigned char ch : value) {
        hash ^= ch;
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string hex64(std::uint64_t value) {
    std::ostringstream output;
    output << std::hex << std::setw(16) << std::setfill('0') << value;
    return output.str();
}

std::uintmax_t file_size_or_zero(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    return ec ? 0 : size;
}

std::string file_modified_token(const std::filesystem::path& path) {
    std::error_code ec;
    const auto value = std::filesystem::last_write_time(path, ec);
    return ec ? "0" : std::to_string(value.time_since_epoch().count());
}

std::string file_identity(const std::filesystem::path& path) {
    const auto absolute = std::filesystem::absolute(path);
    return hex64(fnv1a64(
        absolute.filename().string()
        + "|" + std::to_string(file_size_or_zero(absolute))
        + "|" + file_modified_token(absolute)
    ));
}

std::string csv_identity(const std::string& archive_id, const std::filesystem::path& csv_path) {
    return hex64(fnv1a64(archive_id + "|" + csv_path.filename().string() + "|" + csv_path.string()));
}

bool wildcard_match(const std::string& pattern, const std::string& value) {
    std::size_t p = 0;
    std::size_t v = 0;
    std::size_t star = std::string::npos;
    std::size_t match = 0;

    while (v < value.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == value[v])) {
            ++p;
            ++v;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            match = v;
        } else if (star != std::string::npos) {
            p = star + 1;
            v = ++match;
        } else {
            return false;
        }
    }

    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }

    return p == pattern.size();
}

bool allowed_extension(const std::filesystem::path& path, const IngestionConfig& config) {
    const auto extension = lower(path.extension().string());
    return std::find(config.allowed_extensions.begin(), config.allowed_extensions.end(), extension) != config.allowed_extensions.end();
}

bool allowed_archive_name(const std::filesystem::path& path, const IngestionConfig& config) {
    const auto file_name = lower(path.filename().string());
    for (const auto& rule : config.object_rules) {
        if (lower(rule.name) == "unknown") {
            continue;
        }
        if (wildcard_match(lower(rule.pattern), file_name)) {
            return true;
        }
    }
    return config.object_rules.empty();
}

CatalogContext classify(const std::filesystem::path& archive_path, const IngestionConfig& config) {
    CatalogContext catalog = config.base_catalog;
    catalog.network_element = "Unknown";
    catalog.object_type = "Unknown";

    const auto file_name = lower(archive_path.filename().string());
    for (const auto& rule : config.object_rules) {
        if (wildcard_match(lower(rule.pattern), file_name)) {
            catalog.network_element = rule.network_element;
            catalog.object_type = rule.object_type;
            return catalog;
        }
    }

    return catalog;
}

std::vector<std::filesystem::path> scan_archives(const IngestionConfig& config) {
    std::vector<std::filesystem::path> archives;
    std::error_code ec;
    if (!std::filesystem::exists(config.input_dir, ec)) {
        return archives;
    }

    if (config.recursive_scan) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(config.input_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (entry.is_regular_file(ec) && allowed_extension(entry.path(), config) && allowed_archive_name(entry.path(), config)) {
                archives.push_back(entry.path());
            }
        }
    } else {
        for (const auto& entry : std::filesystem::directory_iterator(config.input_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (entry.is_regular_file(ec) && allowed_extension(entry.path(), config) && allowed_archive_name(entry.path(), config)) {
                archives.push_back(entry.path());
            }
        }
    }

    std::sort(archives.begin(), archives.end());
    return archives;
}

std::filesystem::path dated_catalog_path(const std::filesystem::path& root, const CatalogContext& catalog) {
    return root
        / catalog.vendor
        / catalog.network_domain
        / catalog.network_element
        / catalog.object_type
        / date_part("%Y")
        / date_part("%m")
        / date_part("%d");
}

std::filesystem::path extraction_dir_for(const IngestionConfig& config, const CatalogContext& catalog, const std::filesystem::path& archive) {
    return dated_catalog_path(config.extracted_dir, catalog) / archive.stem();
}

std::filesystem::path target_file_for(const IngestionConfig& config, const RegistryRecord& record, const std::filesystem::path& root) {
    return dated_catalog_path(root, record.catalog) / record.parent_id / record.file_name;
}

void move_record_file(RegistryRecord& record, const std::filesystem::path& target_path) {
    const auto absolute_target = std::filesystem::absolute(target_path);
    if (record.file_path.empty() || record.file_path == absolute_target) {
        return;
    }

    std::filesystem::create_directories(absolute_target.parent_path());
    std::error_code ec;
    std::filesystem::rename(record.file_path, absolute_target, ec);
    if (ec) {
        ec.clear();
        std::filesystem::copy_file(record.file_path, absolute_target, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            std::filesystem::remove(record.file_path, ec);
        }
    }

    if (!ec) {
        record.file_path = absolute_target;
    }
}

std::vector<std::filesystem::path> find_csv_files(const std::filesystem::path& root) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    if (!std::filesystem::exists(root, ec)) {
        return files;
    }

    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (entry.is_regular_file(ec) && lower(entry.path().extension().string()) == ".csv") {
            files.push_back(std::filesystem::absolute(entry.path()));
        }
    }

    std::sort(files.begin(), files.end());
    return files;
}

bool extract_zip(const std::filesystem::path& archive, const std::filesystem::path& output_dir, std::string& message) {
    std::filesystem::create_directories(output_dir);
    const std::string unzip_command =
        "unzip -qq -o "
        + shell_quote(std::filesystem::absolute(archive).string())
        + " -d "
        + shell_quote(std::filesystem::absolute(output_dir).string());

    int code = std::system(unzip_command.c_str());
    if (code == 0) {
        message = "Archive extracted with unzip";
        return true;
    }

    const std::string tar_command =
        "tar -xf "
        + shell_quote(std::filesystem::absolute(archive).string())
        + " -C "
        + shell_quote(std::filesystem::absolute(output_dir).string());

    code = std::system(tar_command.c_str());
    if (code == 0) {
        message = "Archive extracted with tar";
        return true;
    }

    message = "zip extraction failed; unzip/tar command code " + std::to_string(code);
    return false;
}

FileMeta meta_from_record(const RegistryRecord& record) {
    FileMeta meta;
    meta.file_name = record.file_name;
    meta.file_path = record.file_path.string();
    meta.source_name = record.source_name;
    meta.file_size_bytes = record.file_size_bytes;
    meta.md5 = record.id;
    meta.batch_id = record.batch_id;
    meta.catalog = record.catalog;
    return meta;
}

FileMeta operation_meta(const IngestionConfig& config, const std::string& operation) {
    FileMeta meta;
    meta.file_name = operation;
    meta.file_path = config.registry_table;
    meta.source_name = config.app_name;
    meta.md5 = operation;
    meta.catalog = config.base_catalog;
    return meta;
}

void log_status(Logger& logger, const RegistryRecord& record, const std::string& event, const std::string& message) {
    const auto meta = meta_from_record(record);
    if (record.status == ProcessingStatus::ArchiveExtractFailed || record.status == ProcessingStatus::CsvFailed) {
        logger.error(event, meta, ErrorInfo{event, message, "ingestion", std::nullopt});
    } else if (record.status == ProcessingStatus::CsvSkipped) {
        logger.warn(event, meta, message);
    } else {
        logger.info(event, meta, message);
    }
}

bool is_deletable_success_status(ProcessingStatus status) {
    return status == ProcessingStatus::CsvLoaded
        || status == ProcessingStatus::CsvSkipped;
}

bool older_than_retention(const std::filesystem::path& path, int days) {
    std::error_code ec;
    const auto write_time = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return false;
    }

    const auto now = std::filesystem::file_time_type::clock::now();
    return write_time < now - std::chrono::hours(24 * days);
}

void remove_empty_parents(std::filesystem::path path, const std::filesystem::path& stop_at) {
    std::error_code ec;
    path = path.parent_path();
    const auto absolute_stop = std::filesystem::absolute(stop_at, ec);
    while (!path.empty() && path != absolute_stop && std::filesystem::exists(path, ec)) {
        if (!std::filesystem::is_empty(path, ec)) {
            break;
        }
        std::filesystem::remove(path, ec);
        path = path.parent_path();
    }
}

class BulkLoadGuard {
public:
    explicit BulkLoadGuard(IStateRegistry& registry)
        : registry_(registry) {}

    ~BulkLoadGuard() {
        if (started_ && !finished_) {
            try {
                registry_.end_bulk_load();
            } catch (...) {
            }
        }
    }

    void begin() {
        if (!started_) {
            registry_.begin_bulk_load();
            started_ = true;
        }
    }

    void finish() {
        if (started_ && !finished_) {
            registry_.end_bulk_load();
            finished_ = true;
        }
    }

private:
    IStateRegistry& registry_;
    bool started_ = false;
    bool finished_ = false;
};

} // namespace

std::string to_string(ProcessingStatus status) {
    switch (status) {
    case ProcessingStatus::ArchiveDiscovered:
        return "ARCHIVE_DISCOVERED";
    case ProcessingStatus::ArchiveExtracting:
        return "ARCHIVE_EXTRACTING";
    case ProcessingStatus::ArchiveExtracted:
        return "ARCHIVE_EXTRACTED";
    case ProcessingStatus::ArchiveExtractFailed:
        return "ARCHIVE_EXTRACT_FAILED";
    case ProcessingStatus::CsvPending:
        return "CSV_PENDING";
    case ProcessingStatus::CsvProcessing:
        return "CSV_PROCESSING";
    case ProcessingStatus::CsvLoaded:
        return "CSV_LOADED";
    case ProcessingStatus::CsvFailed:
        return "CSV_FAILED";
    case ProcessingStatus::CsvSkipped:
        return "CSV_SKIPPED";
    case ProcessingStatus::Unknown:
    default:
        return "UNKNOWN";
    }
}

ProcessingStatus processing_status_from_string(const std::string& value) {
    const auto status = lower(value);
    if (status == "archive_discovered") {
        return ProcessingStatus::ArchiveDiscovered;
    }
    if (status == "archive_extracting") {
        return ProcessingStatus::ArchiveExtracting;
    }
    if (status == "archive_extracted") {
        return ProcessingStatus::ArchiveExtracted;
    }
    if (status == "archive_extract_failed") {
        return ProcessingStatus::ArchiveExtractFailed;
    }
    if (status == "csv_pending") {
        return ProcessingStatus::CsvPending;
    }
    if (status == "csv_processing") {
        return ProcessingStatus::CsvProcessing;
    }
    if (status == "csv_loaded") {
        return ProcessingStatus::CsvLoaded;
    }
    if (status == "csv_failed") {
        return ProcessingStatus::CsvFailed;
    }
    if (status == "csv_skipped") {
        return ProcessingStatus::CsvSkipped;
    }
    return ProcessingStatus::Unknown;
}

bool is_pending_csv_status(ProcessingStatus status) {
    return status == ProcessingStatus::CsvPending
        || status == ProcessingStatus::CsvProcessing
        || status == ProcessingStatus::CsvFailed;
}

IngestionService::IngestionService(IngestionConfig config)
    : config_(std::move(config)), logger_(config_.log_paths) {}

IngestionService::IngestionService(const std::filesystem::path& config_path)
    : IngestionService(load_config(config_path)) {}

PrepareResult IngestionService::prepare() {
    std::filesystem::create_directories(config_.input_dir);
    std::filesystem::create_directories(config_.extracted_dir);
    std::filesystem::create_directories(config_.loaded_dir);
    std::filesystem::create_directories(config_.failed_dir);
    std::filesystem::create_directories(config_.skipped_dir);
    std::filesystem::create_directories(config_.state_dir);

    cleanup_retention();

    auto registry = make_state_registry(config_);
    BulkLoadGuard bulk_load(*registry);
    PrepareResult result;

    for (const auto& archive_path : scan_archives(config_)) {
        ++result.archives_discovered;

        const auto absolute_archive = std::filesystem::absolute(archive_path);
        const auto archive_id = file_identity(absolute_archive);
        const auto catalog = classify(absolute_archive, config_);
        const auto existing = registry->find_by_id(archive_id);

        if (existing && existing->status == ProcessingStatus::ArchiveExtracted) {
            ++result.archives_skipped;
            auto skipped = *existing;
            skipped.updated_at = utc_now();
            skipped.message = "Archive already extracted";
            registry->upsert(skipped);
            log_status(logger_, skipped, "ARCHIVE_ALREADY_EXTRACTED", skipped.message);
            continue;
        }
        if (existing && existing->status == ProcessingStatus::ArchiveExtractFailed && !config_.retry_failed_extract) {
            ++result.archives_skipped;
            auto skipped = *existing;
            skipped.updated_at = utc_now();
            skipped.message = "Archive extract previously failed; retry is disabled";
            registry->upsert(skipped);
            log_status(logger_, skipped, "ARCHIVE_EXTRACT_RETRY_SKIPPED", skipped.message);
            continue;
        }

        RegistryRecord archive;
        if (existing) {
            archive = *existing;
        }
        bulk_load.begin();
        archive.kind = RegistryKind::Archive;
        archive.id = archive_id;
        archive.status = ProcessingStatus::ArchiveExtracting;
        archive.catalog = catalog;
        archive.source_name = config_.app_name;
        archive.file_name = absolute_archive.filename().string();
        archive.file_path = absolute_archive;
        archive.extracted_dir = extraction_dir_for(config_, catalog, absolute_archive);
        archive.file_size_bytes = file_size_or_zero(absolute_archive);
        archive.modified_token = file_modified_token(absolute_archive);
        archive.updated_at = utc_now();
        if (archive.created_at.empty()) {
            archive.created_at = archive.updated_at;
        }
        archive.message = "Archive extraction started";
        registry->upsert(archive);
        log_status(logger_, archive, "ARCHIVE_EXTRACTING", archive.message);

        std::string extract_message;
        if (!extract_zip(absolute_archive, archive.extracted_dir, extract_message)) {
            ++result.archives_failed;
            archive.status = ProcessingStatus::ArchiveExtractFailed;
            archive.updated_at = utc_now();
            archive.message = extract_message;
            registry->upsert(archive);
            log_status(logger_, archive, "ARCHIVE_EXTRACT_FAILED", extract_message);
            continue;
        }

        ++result.archives_extracted;
        archive.status = ProcessingStatus::ArchiveExtracted;
        archive.updated_at = utc_now();
        archive.message = extract_message;
        registry->upsert(archive);
        log_status(logger_, archive, "ARCHIVE_EXTRACTED", extract_message);

        for (const auto& csv_path : find_csv_files(archive.extracted_dir)) {
            const auto csv_id = csv_identity(archive_id, csv_path);
            auto existing_csv = registry->find_by_id(csv_id);
            if (existing_csv && existing_csv->status == ProcessingStatus::CsvLoaded) {
                continue;
            }

            RegistryRecord csv;
            if (existing_csv) {
                csv = *existing_csv;
            }
            csv.kind = RegistryKind::Csv;
            csv.id = csv_id;
            csv.parent_id = archive_id;
            csv.status = existing_csv ? existing_csv->status : ProcessingStatus::CsvPending;
            csv.catalog = catalog;
            csv.source_name = config_.app_name;
            csv.file_name = csv_path.filename().string();
            csv.file_path = csv_path;
            csv.file_size_bytes = file_size_or_zero(csv_path);
            csv.modified_token = file_modified_token(csv_path);
            csv.updated_at = utc_now();
            if (csv.created_at.empty()) {
                csv.created_at = csv.updated_at;
            }
            if (csv.message.empty()) {
                csv.message = "CSV is pending load";
            }
            registry->upsert(csv);
            log_status(logger_, csv, "CSV_PENDING", csv.message);
        }
    }

    bulk_load.finish();
    result.pending_csv = pending_csv();
    return result;
}

std::vector<CsvFile> IngestionService::pending_csv() const {
    auto registry = make_state_registry(config_);
    std::vector<CsvFile> result;
    for (const auto& record : registry->list_csv_by_statuses({
             ProcessingStatus::CsvPending,
             ProcessingStatus::CsvProcessing,
             ProcessingStatus::CsvFailed
         })) {
        result.push_back(to_csv_file(record));
    }
    return result;
}

void IngestionService::begin_bulk_load() {
    auto registry = make_state_registry(config_);
    const auto meta = operation_meta(config_, "oracle-bulk-load");

    try {
        registry->begin_bulk_load();
        logger_.info("DB_BULK_LOAD_BEGIN", meta, "Bulk load indexes disabled or no-op for current registry backend");
    } catch (const std::exception& ex) {
        logger_.error("DB_BULK_LOAD_BEGIN_FAILED", meta, ErrorInfo{"DB_BULK_LOAD_BEGIN_FAILED", ex.what(), "database_index_management", std::nullopt});
        throw;
    }
}

void IngestionService::end_bulk_load() {
    auto registry = make_state_registry(config_);
    const auto meta = operation_meta(config_, "oracle-bulk-load");

    try {
        registry->end_bulk_load();
        logger_.info("DB_BULK_LOAD_END", meta, "Bulk load indexes rebuilt or no-op for current registry backend");
    } catch (const std::exception& ex) {
        logger_.error("DB_BULK_LOAD_END_FAILED", meta, ErrorInfo{"DB_BULK_LOAD_END_FAILED", ex.what(), "database_index_management", std::nullopt});
        throw;
    }
}

std::optional<CsvFile> IngestionService::find_csv(const std::string& csv_id_or_path) const {
    auto registry = make_state_registry(config_);
    auto record = registry->find_by_id(csv_id_or_path);
    if (!record) {
        record = registry->find_by_path(csv_id_or_path);
    }
    if (!record || record->kind != RegistryKind::Csv) {
        return std::nullopt;
    }
    return to_csv_file(*record);
}

ProcessingStatus IngestionService::status(const std::string& csv_id_or_path) const {
    const auto csv = find_csv(csv_id_or_path);
    return csv ? csv->status : ProcessingStatus::Unknown;
}

CsvFile IngestionService::mark_csv_processing(const std::string& csv_id_or_path, const std::string& batch_id) {
    auto registry = make_state_registry(config_);
    auto record = registry->find_by_id(csv_id_or_path);
    if (!record) {
        record = registry->find_by_path(csv_id_or_path);
    }
    if (!record || record->kind != RegistryKind::Csv) {
        throw std::runtime_error("CSV file is not registered: " + csv_id_or_path);
    }

    record->status = ProcessingStatus::CsvProcessing;
    record->batch_id = batch_id;
    record->updated_at = utc_now();
    record->message = "CSV load started";
    registry->upsert(*record);
    log_status(logger_, *record, "CSV_PROCESSING", record->message);
    return to_csv_file(*record);
}

CsvFile IngestionService::mark_csv_loaded(const std::string& csv_id_or_path, std::size_t rows_loaded, const std::string& message) {
    auto registry = make_state_registry(config_);
    auto record = registry->find_by_id(csv_id_or_path);
    if (!record) {
        record = registry->find_by_path(csv_id_or_path);
    }
    if (!record || record->kind != RegistryKind::Csv) {
        throw std::runtime_error("CSV file is not registered: " + csv_id_or_path);
    }

    record->status = ProcessingStatus::CsvLoaded;
    record->rows_loaded = rows_loaded;
    move_record_file(*record, target_file_for(config_, *record, config_.loaded_dir));
    record->updated_at = utc_now();
    record->message = message.empty() ? "CSV loaded successfully" : message;
    registry->upsert(*record);
    log_status(logger_, *record, "CSV_LOADED", record->message);
    return to_csv_file(*record);
}

CsvFile IngestionService::mark_csv_failed(const std::string& csv_id_or_path, const std::string& error_message) {
    auto registry = make_state_registry(config_);
    auto record = registry->find_by_id(csv_id_or_path);
    if (!record) {
        record = registry->find_by_path(csv_id_or_path);
    }
    if (!record || record->kind != RegistryKind::Csv) {
        throw std::runtime_error("CSV file is not registered: " + csv_id_or_path);
    }

    record->status = ProcessingStatus::CsvFailed;
    move_record_file(*record, target_file_for(config_, *record, config_.failed_dir));
    record->updated_at = utc_now();
    record->message = error_message;
    registry->upsert(*record);
    log_status(logger_, *record, "CSV_FAILED", error_message);
    return to_csv_file(*record);
}

CsvFile IngestionService::mark_csv_skipped(const std::string& csv_id_or_path, const std::string& reason) {
    auto registry = make_state_registry(config_);
    auto record = registry->find_by_id(csv_id_or_path);
    if (!record) {
        record = registry->find_by_path(csv_id_or_path);
    }
    if (!record || record->kind != RegistryKind::Csv) {
        throw std::runtime_error("CSV file is not registered: " + csv_id_or_path);
    }

    record->status = ProcessingStatus::CsvSkipped;
    move_record_file(*record, target_file_for(config_, *record, config_.skipped_dir));
    record->updated_at = utc_now();
    record->message = reason;
    registry->upsert(*record);
    log_status(logger_, *record, "CSV_SKIPPED", reason);
    return to_csv_file(*record);
}

void IngestionService::cleanup_retention() {
    if (config_.retention_days <= 0) {
        return;
    }

    auto registry = make_state_registry(config_);
    auto records = registry->load();
    bool changed = false;

    for (auto& record : records) {
        if (record.kind != RegistryKind::Csv || record.file_path.empty() || !is_deletable_success_status(record.status)) {
            continue;
        }
        if (older_than_retention(record.file_path, config_.retention_days)) {
            std::error_code ec;
            std::filesystem::remove(record.file_path, ec);
            if (!ec) {
                record.message = "Deleted by retention policy";
                record.updated_at = utc_now();
                changed = true;
                remove_empty_parents(
                    record.file_path,
                    record.status == ProcessingStatus::CsvLoaded ? config_.loaded_dir : config_.skipped_dir
                );
            }
        }
    }

    if (config_.delete_input_archives_on_retention) {
        for (const auto& path : scan_archives(config_)) {
            if (older_than_retention(path, config_.retention_days)) {
                std::error_code ec;
                std::filesystem::remove(path, ec);
            }
        }
    }

    for (const auto& root : {std::filesystem::path("./logs/app"), std::filesystem::path("./logs/md5"), std::filesystem::path("./logs/global/app"), std::filesystem::path("./logs/global/md5")}) {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) {
            continue;
        }
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (entry.is_regular_file(ec) && older_than_retention(entry.path(), config_.retention_days)) {
                std::filesystem::remove(entry.path(), ec);
            }
        }
    }

    if (changed) {
        registry->save(records);
    }
}

} // namespace ingestion
