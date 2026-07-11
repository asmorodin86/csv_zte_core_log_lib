#include "ingestion/ingestion_service.hpp"

#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void print_usage() {
    std::cout
        << "csv_zte_core_log_lib\n"
        << "ZTE Core VLR ZIP ingestion logger\n\n"
        << "Usage:\n"
        << "  example_run --config config/app.yaml <command> [args]\n\n"
        << "Main commands:\n"
        << "  prepare                         scan ZIP archives, extract new ones, print pending CSV files\n"
        << "  pending                         print CSV files that are not loaded yet\n"
        << "  status <csv-id-or-path>         print current CSV status\n"
        << "  cleanup                         apply retention policy\n\n"
        << "Loader integration:\n"
        << "  begin-load                      disable configured bulk-load indexes or run begin SQL\n"
        << "  end-load                        rebuild configured bulk-load indexes or run end SQL\n"
        << "  mark-processing <id-or-path> [batch_id]\n"
        << "  mark-loaded <id-or-path> <rows_loaded> [message]\n"
        << "  mark-failed <id-or-path> <error_message>\n"
        << "  mark-skipped <id-or-path> <reason>\n";
}

std::filesystem::path take_config(std::vector<std::string>& args) {
    std::filesystem::path config = "config/app.yaml";
    for (std::size_t i = 1; i + 1 < args.size();) {
        if (args[i] == "--config" || args[i] == "-c") {
            config = args[i + 1];
            args.erase(args.begin() + static_cast<long>(i), args.begin() + static_cast<long>(i + 2));
        } else {
            ++i;
        }
    }
    return config;
}

std::string join_args(const std::vector<std::string>& args, std::size_t first) {
    std::string result;
    for (std::size_t i = first; i < args.size(); ++i) {
        if (!result.empty()) {
            result.push_back(' ');
        }
        result += args[i];
    }
    return result;
}

std::string catalog_label(const ingestion::CatalogContext& catalog) {
    return catalog.vendor + "/" +
           catalog.network_domain + "/" +
           catalog.network_element + "/" +
           catalog.object_type;
}

void print_csv(const ingestion::CsvFile& csv) {
    std::cout
        << std::left
        << std::setw(36) << csv.csv_id << "  "
        << std::setw(18) << ingestion::to_string(csv.status) << "  "
        << std::setw(34) << catalog_label(csv.catalog) << "  "
        << csv.path.string();

    if (!csv.message.empty()) {
        std::cout << " | " << csv.message;
    }
    std::cout << '\n';
}

void print_csv_header() {
    std::cout
        << std::left
        << std::setw(36) << "CSV_ID" << "  "
        << std::setw(18) << "STATUS" << "  "
        << std::setw(34) << "CATALOG" << "  "
        << "PATH\n"
        << std::string(110, '-') << '\n';
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        std::vector<std::string> args;
        args.reserve(static_cast<std::size_t>(argc));
        for (int i = 0; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }

        if (args.size() < 2 || args[1] == "--help" || args[1] == "-h") {
            print_usage();
            return 0;
        }

        const auto config_path = take_config(args);
        if (args.size() < 2) {
            print_usage();
            return 2;
        }

        ingestion::IngestionService service(config_path);
        const auto command = args[1];

        if (command == "prepare") {
            const auto result = service.prepare();
            std::cout
                << "Prepare summary\n"
                << "  archives_discovered: " << result.archives_discovered << '\n'
                << "  archives_extracted:  " << result.archives_extracted << '\n'
                << "  archives_skipped:    " << result.archives_skipped << '\n'
                << "  archives_failed:     " << result.archives_failed << '\n'
                << "  pending_csv:         " << result.pending_csv.size() << "\n\n";
            if (!result.pending_csv.empty()) {
                print_csv_header();
            }
            for (const auto& csv : result.pending_csv) {
                print_csv(csv);
            }
        } else if (command == "pending") {
            const auto pending = service.pending_csv();
            if (!pending.empty()) {
                print_csv_header();
            }
            for (const auto& csv : pending) {
                print_csv(csv);
            }
        } else if (command == "begin-load") {
            service.begin_bulk_load();
            std::cout << "bulk_load_begin_done\n";
        } else if (command == "end-load") {
            service.end_bulk_load();
            std::cout << "bulk_load_end_done\n";
        } else if (command == "status") {
            if (args.size() < 3) {
                throw std::runtime_error("status requires csv id or path");
            }
            const auto csv = service.find_csv(args[2]);
            if (!csv) {
                std::cout << "UNKNOWN\n";
                return 1;
            }
            print_csv_header();
            print_csv(*csv);
        } else if (command == "mark-processing") {
            if (args.size() < 3) {
                throw std::runtime_error("mark-processing requires csv id or path");
            }
            print_csv_header();
            print_csv(service.mark_csv_processing(args[2], args.size() >= 4 ? args[3] : ""));
        } else if (command == "mark-loaded") {
            if (args.size() < 4) {
                throw std::runtime_error("mark-loaded requires csv id/path and rows_loaded");
            }
            print_csv_header();
            print_csv(service.mark_csv_loaded(args[2], static_cast<std::size_t>(std::stoull(args[3])), join_args(args, 4)));
        } else if (command == "mark-failed") {
            if (args.size() < 4) {
                throw std::runtime_error("mark-failed requires csv id/path and error message");
            }
            print_csv_header();
            print_csv(service.mark_csv_failed(args[2], join_args(args, 3)));
        } else if (command == "mark-skipped") {
            if (args.size() < 4) {
                throw std::runtime_error("mark-skipped requires csv id/path and reason");
            }
            print_csv_header();
            print_csv(service.mark_csv_skipped(args[2], join_args(args, 3)));
        } else if (command == "cleanup") {
            service.cleanup_retention();
            std::cout << "cleanup_done\n";
        } else {
            throw std::runtime_error("Unknown command: " + command);
        }

        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Fatal error: " << ex.what() << '\n';
        return 1;
    }
}
