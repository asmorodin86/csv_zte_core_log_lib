# csv_zte_core_log_lib

Production-ready C++ library and CLI scaffold for ZTE Core Network VLR ZIP/CSV ingestion logging.

The library does not parse business CSV content. It owns the operational layer around your external loader: ZIP discovery, extraction state, CSV processing status, deduplication registry, structured logs, database-backed state, and retention.

## What It Does

- Finds incoming ZTE Core ZIP archives.
- Extracts only archives that were not extracted before.
- Registers extracted CSV files and returns the files that still need loading.
- Lets an external loader mark files as `processing`, `loaded`, `failed`, or `skipped`.
- Logs every operation by operation type, catalog node, year, month, and day.
- Keeps files and logs for 90 days by default.
- Never deletes failed CSV files or error logs.
- Supports registry backends: local file, Oracle OCI, PostgreSQL, GreenPlum, and MS SQL Server through ODBC.
- Can take startup paths, file templates, and database settings from `vlr_StartConfiguration/zte_core_VLR_StartConfiguration_lib`.

## Flow

```mermaid
flowchart LR
    A["Incoming ZIP"] --> B["prepare"]
    B --> C{"Already extracted?"}
    C -- "yes" --> D["skip archive"]
    C -- "no" --> E["extract ZIP"]
    E --> F["register CSV"]
    F --> G["pending CSV list"]
    G --> H["external loader"]
    H --> I["mark-loaded / mark-failed / mark-skipped"]
    I --> J["registry + structured logs"]
```

## Repository Layout

```text
config/
  app.yaml
  database_profiles.yaml

include/ingestion/
  config.hpp
  ingestion_service.hpp
  state_registry.hpp
  oracle_state_registry.hpp
  postgres_state_registry.hpp
  odbc_state_registry.hpp
  logger.hpp
  models.hpp

src/
  config.cpp
  ingestion_service.cpp
  state_registry.cpp
  oracle_state_registry.cpp
  postgres_state_registry.cpp
  odbc_state_registry.cpp
  logger.cpp
  main.cpp

sql/
  oracle/
  postgresql/
  greenplum/
  mssql/

scripts/
  init_registry.sh
```

## Build

Target environment:

- CentOS 7.5 / Rocky Linux compatible deployment
- CMake 3.29
- C++20 compiler
- `spdlog`
- `yaml-cpp`
- system `unzip`

There is no separate CMake standard called C++21. Use C++20.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Build with local StartConfiguration checkout:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_START_CONFIGURATION_ROOT=/opt/vlr_StartConfiguration/zte_core_VLR_StartConfiguration_lib

cmake --build build -j
```

If `INGESTION_START_CONFIGURATION_ROOT` is not set, CMake fetches:

```text
https://github.com/asmorodin86/vlr_StartConfiguration.git
```

## Optional Database Backends

Oracle OCI:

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

PostgreSQL / GreenPlum:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_WITH_POSTGRES_LIBPQ=ON

cmake --build build -j
```

MS SQL Server through ODBC:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_WITH_ODBC=ON

cmake --build build -j
```

## StartConfiguration Integration

`config/app.yaml` can delegate startup configuration to:

```text
vlr_StartConfiguration/zte_core_VLR_StartConfiguration_lib/StartConfiguration/config
```

Runtime setup:

```bash
export VLR_START_CONFIGURATION_DIR=/opt/vlr_StartConfiguration/zte_core_VLR_StartConfiguration_lib/StartConfiguration/config
./build/example_run --config config/app.yaml prepare
```

The library reads directly:

- `ExportDirProperties.json` for incoming and extracted directories;
- `ExportFilesProperties.json` for ZTE Core file templates;
- `oracle.conf`, `postgres.conf`, `greenplum.conf`, or `sqlserver.conf` for selected database settings.

These directories are derived from `ExportDirProperties.json.base` because they are not explicit fields in StartConfiguration yet:

- `<base>/Archive`
- `<base>/Loaded`
- `<base>/Failed`
- `<base>/Skipped`
- `<base>/State`

Logger-only settings remain in `config/app.yaml`:

- retention policy;
- registry table and index maintenance settings;
- local/global log split rules.

## Runtime Storage

Extracted CSV:

```text
data/extracted/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_name>/*.csv
```

External processing results:

```text
data/loaded/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_id>/*.csv
data/failed/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_id>/*.csv
data/skipped/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/<archive_id>/*.csv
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

## CLI

Prepare files and print not-loaded CSV list:

```bash
./build/example_run --config config/app.yaml prepare
```

Show pending CSV files:

```bash
./build/example_run --config config/app.yaml pending
```

Check one CSV:

```bash
./build/example_run --config config/app.yaml status "<csv-id-or-path>"
```

Commands for the external loader:

```bash
./build/example_run --config config/app.yaml mark-processing "<csv-id-or-path>" "batch-20260702-001"
./build/example_run --config config/app.yaml begin-load
# external loader writes rows to Oracle/PostgreSQL/GreenPlum/MS SQL Server
./build/example_run --config config/app.yaml end-load
./build/example_run --config config/app.yaml mark-loaded "<csv-id-or-path>" 12500 "loaded to target database"
./build/example_run --config config/app.yaml mark-failed "<csv-id-or-path>" "target database insert failed"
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

        // External loader reads csv.path and writes rows to the target database.

        service.end_bulk_load();
        load_window_open = false;
        service.mark_csv_loaded(csv.csv_id, 12500, "loaded to target database");
    } catch (const std::exception& ex) {
        if (load_window_open) {
            service.end_bulk_load();
        }
        service.mark_csv_failed(csv.csv_id, ex.what());
    }
}
```

## Registry Backends

Select the backend in `config/app.yaml`:

```yaml
registry:
  backend: "oracle" # file, oracle, postgres, greenplum, mssql
  table: "ZTE_CORE_INGESTION_REGISTRY"
```

DDL scripts:

```text
sql/oracle/zte_core_ingestion_registry.sql
sql/postgresql/zte_core_ingestion_registry.sql
sql/greenplum/zte_core_ingestion_registry.sql
sql/mssql/zte_core_ingestion_registry.sql
```

Initialize the registry table:

```bash
scripts/init_registry.sh oracle
scripts/init_registry.sh postgres
scripts/init_registry.sh greenplum
scripts/init_registry.sh mssql
```

Index behavior:

- Oracle: `begin-load` marks configured indexes unusable; `end-load` rebuilds them.
- MS SQL Server: `begin-load` disables configured indexes; `end-load` rebuilds them.
- PostgreSQL and GreenPlum: use `bulk_load_begin_sql` and `bulk_load_end_sql` for explicit custom SQL if index maintenance is required.
- Status updates never disable, drop, or rebuild indexes.
- Do not include the unique file identity index in `bulk_load_indexes`.

## Retention

Default retention is 90 days.

The library can delete:

- loaded CSV files;
- skipped CSV files;
- app/md5 logs older than retention.

The library does not delete:

- failed CSV files;
- failed ZIP extraction records;
- error logs;
- input ZIP archives by default.

```yaml
retention:
  days: 90
  delete_input_archives: false
```
