# csv_zte_core_log_lib

C++20 library and CLI scaffold for ZTE Core Network ZIP ingestion logging.

It handles the operational layer around your loader:

- scans incoming ZIP archives;
- extracts only archives that were not extracted before;
- registers extracted CSV files;
- returns the CSV files that are not loaded yet;
- lets an external product mark CSV files as processing, loaded, failed, or skipped;
- writes operation logs by operation type, catalog node, year, month, and day;
- applies a 90-day retention policy without deleting failed CSV files or error logs.

## Project Structure

```text
CMakeLists.txt
config/app.yaml
sql/zte_core_ingestion_registry.sql

include/ingestion/
  config.hpp
  ingestion_service.hpp
  state_registry.hpp
  models.hpp
  logger.hpp
  md5_registry.hpp
  file_processor.hpp
  catalog_path_resolver.hpp

src/
  config.cpp
  ingestion_service.cpp
  state_registry.cpp
  logger.cpp
  file_processor.cpp
  catalog_path_resolver.cpp
  main.cpp
```

## Build On Linux

Target:

- CentOS 7.5
- CMake 3.29
- C++20 compiler
- `spdlog`
- `yaml-cpp`
- system `unzip` command

There is no separate CMake standard named C++21. Use C++20.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Artifacts:

```text
build/libcsv_zte_core_log_lib.a
build/example_run
```

## Runtime Layout

Incoming ZIP files:

```text
data/incoming/ZTE/Core/
```

Extracted CSV files:

```text
data/extracted/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_name>/*.csv
```

After external processing:

```text
data/loaded/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_id>/*.csv
data/failed/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_id>/*.csv
data/skipped/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_id>/*.csv
```

State registry:

```text
state/registry.tsv
```

Logs:

```text
logs/app/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/app-YYYY-MM-DD.log
logs/errors/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/errors-YYYY-MM-DD.log
logs/md5/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/md5-YYYY-MM-DD.log
logs/global/app/YYYY/MM/global-app-YYYY-MM.log
logs/global/errors/YYYY/MM/global-errors-YYYY-MM.log
logs/global/md5/YYYY/MM/global-md5-YYYY-MM.log
```

## Configured File Types

`config/app.yaml` is prepared for:

```text
MSC_VLR_LAC_Subscribers_CSV_*.zip      -> MSC_VLR / LAC_Subscribers
MSC_VLR_Subscribers_CSV_*.zip          -> MSC_VLR / Subscribers
MSC_OSH_VLR_LAC_Subscribers_*.zip      -> MSC_OSH_VLR / LAC_Subscribers
MSC_OSH_VLR_Subscribers_*.zip          -> MSC_OSH_VLR / Subscribers
```

## CLI Commands

Prepare files: scan ZIPs, extract new archives, register CSVs, print not-loaded CSV list.

```bash
./build/example_run --config config/app.yaml prepare
```

Print CSV files that are not loaded yet:

```bash
./build/example_run --config config/app.yaml pending
```

Check one CSV status:

```bash
./build/example_run --config config/app.yaml status "<csv-id-or-path>"
```

Commands for your external loader:

```bash
./build/example_run --config config/app.yaml mark-processing "<csv-id-or-path>" "<batch-id>"
./build/example_run --config config/app.yaml mark-loaded "<csv-id-or-path>" 12500 "loaded to Oracle"
./build/example_run --config config/app.yaml mark-failed "<csv-id-or-path>" "Oracle insert failed"
./build/example_run --config config/app.yaml mark-skipped "<csv-id-or-path>" "manual skip"
```

Apply retention:

```bash
./build/example_run --config config/app.yaml cleanup
```

## C++ API

```cpp
#include "ingestion/ingestion_service.hpp"

ingestion::IngestionService service("config/app.yaml");

auto prepare_result = service.prepare();
auto csv_files = service.pending_csv();

for (const auto& csv : csv_files) {
    service.mark_csv_processing(csv.csv_id, "batch-20260702-001");

    try {
        // Your external loader reads csv.path and loads it to Oracle.
        service.mark_csv_loaded(csv.csv_id, 12500, "loaded to Oracle");
    } catch (const std::exception& ex) {
        service.mark_csv_failed(csv.csv_id, ex.what());
    }
}
```

## Retention Rules

Default retention is 90 days.

The library can delete:

- CSV files with `CSV_LOADED`;
- CSV files with `CSV_SKIPPED`;
- app/md5 logs older than retention.

The library does not delete:

- CSV files with `CSV_FAILED`;
- failed ZIP extraction records;
- error logs;
- input ZIP archives by default.

Input ZIP deletion is disabled by default:

```yaml
retention:
  days: 90
  delete_input_archives: false
```

## Registry Backends

The current working backend is a local TSV file:

```text
state/registry.tsv
```

Oracle DDL is provided here:

```text
sql/zte_core_ingestion_registry.sql
```

An Oracle-backed registry can be added behind the same service/API later.
