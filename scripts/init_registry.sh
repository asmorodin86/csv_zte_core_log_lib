#!/usr/bin/env bash
set -euo pipefail

DB_TYPE="${1:-${DB_TYPE:-oracle}}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

case "${DB_TYPE}" in
    oracle|oci)
        : "${ORACLE_CONNECT:?Set ORACLE_CONNECT, example: user/password@host:1521/service}"
        sqlplus "${ORACLE_CONNECT}" @"${ROOT_DIR}/sql/oracle/zte_core_ingestion_registry.sql"
        ;;

    postgres|postgresql)
        : "${POSTGRES_URL:?Set POSTGRES_URL, example: postgresql://user:password@host:5432/dbname}"
        psql "${POSTGRES_URL}" -f "${ROOT_DIR}/sql/postgresql/zte_core_ingestion_registry.sql"
        ;;

    greenplum|gp)
        : "${GREENPLUM_URL:?Set GREENPLUM_URL, example: postgresql://user:password@host:5432/dbname}"
        psql "${GREENPLUM_URL}" -f "${ROOT_DIR}/sql/greenplum/zte_core_ingestion_registry.sql"
        ;;

    mssql|sqlserver|ms_sql)
        : "${MSSQL_SERVER:?Set MSSQL_SERVER}"
        : "${MSSQL_DATABASE:?Set MSSQL_DATABASE}"
        : "${MSSQL_USER:?Set MSSQL_USER}"
        : "${MSSQL_PASSWORD:?Set MSSQL_PASSWORD}"
        sqlcmd \
            -S "${MSSQL_SERVER}" \
            -d "${MSSQL_DATABASE}" \
            -U "${MSSQL_USER}" \
            -P "${MSSQL_PASSWORD}" \
            -i "${ROOT_DIR}/sql/mssql/zte_core_ingestion_registry.sql"
        ;;

    *)
        echo "Unsupported DB_TYPE: ${DB_TYPE}" >&2
        echo "Use one of: oracle, postgres, greenplum, mssql" >&2
        exit 2
        ;;
esac
