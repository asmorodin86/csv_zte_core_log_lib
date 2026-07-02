#pragma once

#include "config.hpp"
#include "logger.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ingestion {

class IngestionService {
public:
    explicit IngestionService(IngestionConfig config);
    explicit IngestionService(const std::filesystem::path& config_path);

    PrepareResult prepare();
    std::vector<CsvFile> pending_csv() const;

    void begin_bulk_load();
    void end_bulk_load();

    std::optional<CsvFile> find_csv(const std::string& csv_id_or_path) const;
    ProcessingStatus status(const std::string& csv_id_or_path) const;

    CsvFile mark_csv_processing(const std::string& csv_id_or_path, const std::string& batch_id = {});
    CsvFile mark_csv_loaded(const std::string& csv_id_or_path, std::size_t rows_loaded, const std::string& message = {});
    CsvFile mark_csv_failed(const std::string& csv_id_or_path, const std::string& error_message);
    CsvFile mark_csv_skipped(const std::string& csv_id_or_path, const std::string& reason);

    void cleanup_retention();

private:
    IngestionConfig config_;
    Logger logger_;
};

} // namespace ingestion
