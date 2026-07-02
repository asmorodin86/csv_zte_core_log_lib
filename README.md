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
  oracle_state_registry.hpp
  state_registry.hpp
  models.hpp
  logger.hpp
  md5_registry.hpp
  file_processor.hpp
  catalog_path_resolver.hpp

src/
  config.cpp
  ingestion_service.cpp
  oracle_state_registry.cpp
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
- Oracle Instant Client SDK, only when building with OCI backend

There is no separate CMake standard named C++21. Use C++20.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Build with Oracle OCI backend:

```bash
export ORACLE_HOME=/opt/oracle/instantclient_21_13
export LD_LIBRARY_PATH="$ORACLE_HOME:${LD_LIBRARY_PATH}"

cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_WITH_ORACLE_OCI=ON \
  -DOCI_INCLUDE_DIR="$ORACLE_HOME/sdk/include" \
  -DOCI_LIBRARY="$ORACLE_HOME/libclntsh.so"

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

Optional commands around a mass Oracle load:

```bash
./build/example_run --config config/app.yaml begin-load
./build/example_run --config config/app.yaml end-load
```

Check one CSV status:

```bash
./build/example_run --config config/app.yaml status "<csv-id-or-path>"
```

Commands for your external loader:

```bash
./build/example_run --config config/app.yaml mark-processing "<csv-id-or-path>" "<batch-id>"
./build/example_run --config config/app.yaml begin-load
# external Oracle loader reads the CSV and inserts rows
./build/example_run --config config/app.yaml end-load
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

    bool load_window_open = false;
    try {
        service.begin_bulk_load();
        load_window_open = true;
        // Your external loader reads csv.path and loads it to Oracle.
        service.end_bulk_load();
        load_window_open = false;

        service.mark_csv_loaded(csv.csv_id, 12500, "loaded to Oracle");
    } catch (const std::exception& ex) {
        if (load_window_open) {
            service.end_bulk_load();
        }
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

File backend:

```yaml
registry:
  backend: "file"
```

```text
state/registry.tsv
```

Oracle OCI backend:

```yaml
registry:
  backend: "oracle"
  table: "ZTE_CORE_INGESTION_REGISTRY"
  manage_indexes_on_bulk_load: true
  bulk_load_indexes:
    - "IDX_ZTE_CORE_PARENT_FILE"
    - "IDX_ZTE_CORE_CATALOG_STATUS"
    - "IDX_ZTE_CORE_UPDATED_AT"
    - "IDX_ZTE_CORE_BATCH_ID"

database:
  type: "oracle"
  connect_string: "host:1521/service"
  user: "INGEST_USER"
  password_env: "ORACLE_PASSWORD"
```

Oracle DDL:

```text
sql/zte_core_ingestion_registry.sql
```

During `prepare()` the Oracle backend can disable only the indexes listed in `bulk_load_indexes`.
This happens lazily: indexes are touched only when a new or retried archive is actually being registered/extracted.
Before disabling them, the backend runs:

```sql
ALTER SESSION SET SKIP_UNUSABLE_INDEXES=TRUE
```

```sql
ALTER INDEX <index> UNUSABLE
```

At the end of `prepare()` it rebuilds them:

```sql
ALTER INDEX <index> REBUILD
```

For an external loader you can also call explicit commands before and after the load:

```text
begin-load
end-load
```

`begin-load` disables the configured indexes, and `end-load` rebuilds them.
If the actual loader uses its own Oracle session, set `SKIP_UNUSABLE_INDEXES=TRUE` in that loader session as well.

Status updates do not disable or rebuild indexes:

```text
mark-processing
mark-loaded
mark-failed
mark-skipped
```

Do not include the unique index `UQ_ZTE_CORE_FILE_ID` in `bulk_load_indexes`.
