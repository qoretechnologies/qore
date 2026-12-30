#!/bin/sh

start_postgres() {
    docker run --name=postgres --network=host -e POSTGRES_PASSWORD=qore -e TZ=Europe/Prague -e PGTZ=Europe/Prague -d pgvector/pgvector:pg18

    # wait for PostgreSQL server to start
    printf "waiting on PostgreSQL server: "
    waited=0
    while true; do
        ver=`qore -ne 'try { printf("%s", (new Datasource("pgsql:postgres/qore@postgres%localhost:5432")).getServerVersion()); } catch () {}'`
        if [ -n "$ver" ]; then
            echo ": started server version $ver"
            break
        fi

        # 30 second time limit
        if [ $waited -eq 30 ]; then
            echo && echo "Waited too long for PostgreSQL to start; aborting build."
            exit 1
        fi
        printf .
        # sleep for 1 second
        sleep 1
        waited=$((waited+1))
    done

    export QORE_DB_USER=postgres
    export QORE_DB_PASS=qore
    export QORE_DB_NAME=postgres
    export QORE_DB_HOST=`qore -ne 'printf("%s", (map $1.address, get_netif_list(), $1.family == AF_INET && $1.address !~ /^127/ && $1.address !~ /\.0$/)[0]);'`
    export QORE_DB_CONNSTR_PGSQL=pgsql:${QORE_DB_USER}/${QORE_DB_PASS}@${QORE_DB_NAME}%${QORE_DB_HOST}
    _pg_xtrace=0
    case $- in *x*) _pg_xtrace=1; set +x;; esac
    _pgjdbc_jar="${QORE_PGJDBC_JAR:-/usr/share/java/postgresql.jar}"
    if [ -r "${_pgjdbc_jar}" ]; then
        export QORE_DB_CONNSTR_JDBC_PGSQL="jdbc:${QORE_DB_USER}/${QORE_DB_PASS}@db{url=jdbc:postgresql://${QORE_DB_HOST}:5432/${QORE_DB_NAME},classpath=${_pgjdbc_jar}}"
    fi
    unset _pgjdbc_jar
    [ "${_pg_xtrace}" = 1 ] && set -x
    unset _pg_xtrace

    # make sure we can access the DB
    qore -nX "(new Datasource(\"${QORE_DB_CONNSTR_PGSQL}\")).getServerVersion()"

    # enable the extensions that tests use if available: an extension is an object of the whole database, which
    # concurrent test runs share, so that tests do not create or drop extensions; database-wide objects that a
    # test creates take a name of its run (PgsqlRunSchema::getAuxName()) (qore#6716, qore#6717)
    psql -Upostgres -h ${QORE_DB_HOST} -c "create extension if not exists vector;" ${QORE_DB_NAME} 2>/dev/null || true
    psql -Upostgres -h ${QORE_DB_HOST} -c "create extension if not exists postgres_fdw;" ${QORE_DB_NAME} 2>/dev/null || true
}

setup_postgres_on_host() {
    # add env vars to environment file and load it
    # NOTE: must convert to lower case only, or the psql commands below will fail
    env_file="${ENV_FILE:-/tmp/env.sh}"
    user=qore_test_`qore -lUtil -ne 'printf("%s", get_random_string(10));' | tr A-Z a-z`
    notemp_user="${user}_notemp"
    echo export QORE_DB_USER=${user} >> "${env_file}"
    echo export QORE_DB_PASS=qore >> "${env_file}"
    echo export QORE_DB_NAME=${user} >> "${env_file}"
    echo export QORE_DB_HOST=${RUNNER_HOST:=pgsql} >> "${env_file}"
    systemdb=pgsql:${user}/qore@${user}%${RUNNER_HOST:=pgsql}
    echo export QORE_DB_CONNSTR_PGSQL=${systemdb} >> "${env_file}"
    echo export QORE_DB_CONNSTR=${systemdb} >> "${env_file}"

    # Companion role without TEMP privilege for PgsqlPartitionAlignment.qtest (qore#8788), and optional JDBC
    # PostgreSQL datasource when postgresql.jar is present (silent when missing); never print either connection string
    # even when xtrace is enabled.
    _pg_xtrace=0
    case $- in *x*) _pg_xtrace=1; set +x;; esac
    _pgjdbc_jar="${QORE_PGJDBC_JAR:-/usr/share/java/postgresql.jar}"
    {
        echo '{ _qore_env_x=0; case $- in *x*) _qore_env_x=1; set +x;; esac; } 2>/dev/null'
        printf "export QORE_DB_CONNSTR_PGSQL_NOTEMP='pgsql:%s/qore@%s%%%s'\n" \
            "${notemp_user}" "${user}" "${RUNNER_HOST:=pgsql}"
        if [ -r "${_pgjdbc_jar}" ]; then
            printf "export QORE_DB_CONNSTR_JDBC_PGSQL='jdbc:%s/qore@db{url=jdbc:postgresql://%s:5432/%s,classpath=%s}'\n" \
                "${user}" "${RUNNER_HOST:=pgsql}" "${user}" "${_pgjdbc_jar}"
        fi
        echo '{ [ "$_qore_env_x" = 1 ] && set -x; unset _qore_env_x; } 2>/dev/null'
    } >> "${env_file}"
    unset _pgjdbc_jar
    [ "${_pg_xtrace}" = 1 ] && set -x
    unset _pg_xtrace

    # if we have a password for the local postgres user, then use it and connect to localhost as well
    if [ -n "${POSTGRES_PASSWORD_MAP}" ]; then
        PGPASSWORD=`qore -l Util -ne "printf(\"%s\", parse_to_qore_value(\"${POSTGRES_PASSWORD_MAP}\"){\"${RUNNER_HOST:=pgsql}\"});"`
        if [ -n "${PGPASSWORD}" ]; then
            echo export PGPASSWORD=${PGPASSWORD} >> "${env_file}"
            echo export PSQL_ARGS=\"-h ${RUNNER_HOST:=pgsql}\" >> "${env_file}"
        fi
    fi

    . "${env_file}"

    # create user for test; CREATEROLE lets SqlUtil's PgsqlBoundedTransaction.qtest and PgsqlAlignCatalog.qtest create
    # (and drop) the roles their tests need, CREATEDB lets PgsqlAlignCatalog.qtest create (and drop) its LATIN1 test
    # database, and the companion *_notemp role has CONNECT without TEMP for PgsqlPartitionAlignment.qtest (no superuser)
    cat <<EOF | psql -Upostgres ${PSQL_ARGS}
create database ${QORE_DB_NAME} encoding = 'utf8';
\connect ${QORE_DB_NAME};
create extension if not exists vector;
create extension if not exists postgres_fdw;
revoke temp on database ${QORE_DB_NAME} from public;
create user ${QORE_DB_USER} password 'qore' createrole createdb;
grant usage on foreign data wrapper postgres_fdw to ${QORE_DB_USER};
grant create, connect, temp on database ${QORE_DB_NAME} to ${QORE_DB_USER};
grant select on all tables in schema pg_catalog to ${QORE_DB_USER};
grant all on schema public to ${QORE_DB_USER};
create user ${QORE_DB_USER}_notemp password 'qore';
grant connect on database ${QORE_DB_NAME} to ${QORE_DB_USER}_notemp;
EOF
    echo created pgsql user ${QORE_DB_USER} and db ${QORE_DB_NAME}

    # make sure we can access the DB
    qore -nX "(new Datasource(\"${QORE_DB_CONNSTR_PGSQL}\")).getServerVersion()"

    export POSTGRES_HOST=1
}

cleanup_postgres_on_host() {
    if [ "${POSTGRES_HOST}" = "1" ]; then
        # drop postgresql test users and database
        cat <<EOF | psql -Upostgres ${PSQL_ARGS}
drop owned by ${QORE_DB_USER};
drop owned by ${QORE_DB_USER}_notemp;
drop database ${QORE_DB_NAME} with (force);
drop role ${QORE_DB_USER};
drop role if exists ${QORE_DB_USER}_notemp;
EOF
        echo dropped pgsql user ${QORE_DB_USER}
    fi
}

