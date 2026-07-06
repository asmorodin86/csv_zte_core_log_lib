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

Startup configuration is taken from
[`vlr_StartConfiguration/zte_core_VLR_StartConfiguration_lib`](https://github.com/asmorodin86/vlr_StartConfiguration/tree/main/zte_core_VLR_StartConfiguration_lib)
when `start_configuration.enabled: true`.

## Project Structure

```text
CMakeLists.txt
config/app.yaml
config/database_profiles.yaml
sql/zte_core_ingestion_registry.sql
sql/oracle/zte_core_ingestion_registry.sql
sql/postgresql/zte_core_ingestion_registry.sql
sql/greenplum/zte_core_ingestion_registry.sql
sql/mssql/zte_core_ingestion_registry.sql
scripts/init_registry.sh

include/ingestion/
  config.hpp
  ingestion_service.hpp
  odbc_state_registry.hpp
  oracle_state_registry.hpp
  postgres_state_registry.hpp
  state_registry.hpp
  models.hpp
  logger.hpp
  md5_registry.hpp
  file_processor.hpp
  catalog_path_resolver.hpp

src/
  config.cpp
  ingestion_service.cpp
  odbc_state_registry.cpp
  oracle_state_registry.cpp
  postgres_state_registry.cpp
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
- PostgreSQL `libpq` headers/libs, only when building PostgreSQL or GreenPlum backend
- unixODBC and Microsoft ODBC Driver, only when building MS SQL Server backend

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

Build with PostgreSQL/GreenPlum backend:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_WITH_POSTGRES_LIBPQ=ON

cmake --build build -j
```

Build with MS SQL Server backend:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_WITH_ODBC=ON

cmake --build build -j
```

Build with all database backends:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_WITH_ORACLE_OCI=ON \
  -DINGESTION_WITH_POSTGRES_LIBPQ=ON \
  -DINGESTION_WITH_ODBC=ON \
  -DOCI_INCLUDE_DIR="$ORACLE_HOME/sdk/include" \
  -DOCI_LIBRARY="$ORACLE_HOME/libclntsh.so"

cmake --build build -j
```

Build with local StartConfiguration checkout:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DINGESTION_START_CONFIGURATION_ROOT=/opt/vlr_StartConfiguration/zte_core_VLR_StartConfiguration_lib

cmake --build build -j
```

If `INGESTION_START_CONFIGURATION_ROOT` is not set, CMake fetches
`https://github.com/asmorodin86/vlr_StartConfiguration.git` and builds the
`zte_core_VLR_StartConfiguration_lib` subproject.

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

State registry, when `registry.backend: "file"`:

```text
state/registry.tsv
```

When `registry.backend` is `oracle`, `postgres`, `greenplum`, or `mssql`, the same registry is stored in the configured database table.

Logs:

```text
logs/app/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/app-YYYY-MM-DD.log
logs/errors/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/errors-YYYY-MM-DD.log
logs/md5/ZTE/Core/<network_element>/<object_type>/YYYY/MM/DD/md5-YYYY-MM-DD.log
logs/global/app/YYYY/MM/global-app-YYYY-MM.log
logs/global/errors/YYYY/MM/global-errors-YYYY-MM.log
logs/global/md5/YYYY/MM/global-md5-YYYY-MM.log
```

## StartConfiguration

`config/app.yaml` now has a `start_configuration` section:

```yaml
start_configuration:
  enabled: true
  config_dir_env: "VLR_START_CONFIGURATION_DIR"
  config_dir: ""
  group: "CN"
  database: "oracle"
  database_config: ""
```

Set the config directory before running:

```bash
export VLR_START_CONFIGURATION_DIR=/opt/vlr_StartConfiguration/zte_core_VLR_StartConfiguration_lib/StartConfiguration/config
```

The logger reads these values directly from StartConfiguration:

- export/input directory from `ExportDirProperties.json`;
- extract directory from `ExportDirProperties.json`;
- file templates from `ExportFilesProperties.json`;
- selected database config from `oracle.conf`, `postgres.conf`, `greenplum.conf`, or `sqlserver.conf`;
- database type, data source, user, password env/file resolution, schema/search path, app name, and timezone where available.

The logger derives these paths from `ExportDirProperties.json.base` because they are not explicit fields in StartConfiguration yet:

- archive directory: `<base>/Archive`;
- loaded directory: `<base>/Loaded`;
- failed directory: `<base>/Failed`;
- skipped directory: `<base>/Skipped`;
- state directory: `<base>/State`.

Logger-only settings still live in `config/app.yaml` because they are not present in `zte_core_VLR_StartConfiguration_lib` yet:

- retention policy;
- registry table name and registry indexes;
- local/global log split rules.

## Configured File Types

When StartConfiguration is enabled, file templates come from:

```text
ExportFilesProperties.json
```

Current templates:

```text
msc_vlr_lac_subscribers      -> MSC_VLR / LAC_Subscribers
msc_vlr_subscribers          -> MSC_VLR / Subscribers
msc_osh_vlr_lac_subscribers  -> MSC_OSH_VLR / LAC_Subscribers
msc_osh_vlr_subscribers      -> MSC_OSH_VLR / Subscribers
```

Matching is case-insensitive and applies to `.zip` files.

## CLI Commands

Prepare files: scan ZIPs, extract new archives, register CSVs, print not-loaded CSV list.

```bash
./build/example_run --config config/app.yaml prepare
```

Print CSV files that are not loaded yet:

```bash
./build/example_run --config config/app.yaml pending
```

Optional commands around a mass database load:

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
# external loader reads the CSV and inserts rows into the configured target database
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
        // Your external loader reads csv.path and loads it to the configured target database.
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

The active database is selected in `config/app.yaml`.
Ready-to-copy snippets are also available in:

```text
config/database_profiles.yaml
```

Supported registry backends:

```text
file
oracle
postgres
greenplum
mssql
```

File backend stores state locally:

```yaml
registry:
  backend: "file"
```

```text
state/registry.tsv
```

Oracle OCI:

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
  schema: "INGESTION"
  user: "INGEST_USER"
  password_env: "ORACLE_PASSWORD"
```

PostgreSQL:

```yaml
registry:
  backend: "postgres"
  table: "zte_core_ingestion_registry"
  manage_indexes_on_bulk_load: false

database:
  type: "postgres"
  host: "127.0.0.1"
  port: 5432
  dbname: "ingestion"
  schema: "public"
  user: "ingest_user"
  password_env: "POSTGRES_PASSWORD"
```

GreenPlum:

```yaml
registry:
  backend: "greenplum"
  table: "zte_core_ingestion_registry"
  manage_indexes_on_bulk_load: false

database:
  type: "greenplum"
  host: "127.0.0.1"
  port: 5432
  dbname: "ingestion"
  schema: "public"
  user: "ingest_user"
  password_env: "GREENPLUM_PASSWORD"
```

MS SQL Server through ODBC:

```yaml
registry:
  backend: "mssql"
  table: "ZTE_CORE_INGESTION_REGISTRY"
  manage_indexes_on_bulk_load: true
  bulk_load_indexes:
    - "IDX_ZTE_CORE_PARENT_FILE"
    - "IDX_ZTE_CORE_CATALOG_STATUS"
    - "IDX_ZTE_CORE_UPDATED_AT"
    - "IDX_ZTE_CORE_BATCH_ID"

database:
  type: "mssql"
  host: "127.0.0.1"
  port: 1433
  dbname: "ingestion"
  schema: "dbo"
  user: "ingest_user"
  password_env: "MSSQL_PASSWORD"
  # Optional. If omitted, host/port/dbname/user/password_env are used.
  # odbc_connection_string: "Driver={ODBC Driver 18 for SQL Server};Server=127.0.0.1,1433;Database=ingestion;UID=ingest_user;PWD=<password>;TrustServerCertificate=yes;"
```

DDL scripts:

```text
sql/oracle/zte_core_ingestion_registry.sql
sql/postgresql/zte_core_ingestion_registry.sql
sql/greenplum/zte_core_ingestion_registry.sql
sql/mssql/zte_core_ingestion_registry.sql
```

Initialize registry table:

```bash
scripts/init_registry.sh oracle
scripts/init_registry.sh postgres
scripts/init_registry.sh greenplum
scripts/init_registry.sh mssql
```

Index behavior:

- Oracle: `begin-load` runs `ALTER SESSION SET SKIP_UNUSABLE_INDEXES=TRUE`, then `ALTER INDEX <index> UNUSABLE`; `end-load` runs `ALTER INDEX <index> REBUILD`.
- MS SQL Server: `begin-load` runs `ALTER INDEX <index> ON <table> DISABLE`; `end-load` runs `ALTER INDEX <index> ON <table> REBUILD`.
- PostgreSQL and GreenPlum: there is no safe native `ALTER INDEX DISABLE`; use `bulk_load_begin_sql` and `bulk_load_end_sql` if you really need custom drop/recreate or maintenance commands.

Example custom SQL for PostgreSQL/GreenPlum:

```yaml
registry:
  manage_indexes_on_bulk_load: true
  bulk_load_begin_sql:
    - "DROP INDEX IF EXISTS idx_target_table_col1"
  bulk_load_end_sql:
    - "CREATE INDEX idx_target_table_col1 ON target_table (col1)"
```

Status updates do not disable, drop, or rebuild indexes:

```text
mark-processing
mark-loaded
mark-failed
mark-skipped
```

Do not include the unique index `UQ_ZTE_CORE_FILE_ID` in `bulk_load_indexes`.
