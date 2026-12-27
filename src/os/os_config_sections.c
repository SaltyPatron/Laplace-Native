#include "os_config_internal.h"
#include <limits.h>

/* ---- laplace.config/v1 section applier ---- */

static bool apply_v1_scope(const lp_json *j, uint32_t obj, os_config_t *c, bool explicit_src,
                           uint32_t *pinned_mask, char *err, size_t err_cap) {
    static const char *const db_keys[] = {
        "conninfo", "host", "hostaddr", "port", "database", "user", "role",
        "sslmode", "sslrootcert", "require_auth", "passfile", "connect_timeout", "pool_size", NULL
    };
    static const char *const path_keys[] = {
        "release", "tier0", "flags", "highway", "chess", "recipes", "grammars",
        "firmware", "chess_firmware", "manifest", "ucd", "syzygy",
        "data", "models", "work", "source", "engine", NULL
    };
    static const char *const rt_keys[] = {
        "threads", "isa", "tier0_branches", "highway_branches",
        "batch_mb", "nodes_per_mb", "publish_grain_bytes", "working_set_bytes",
        "record_window_bytes", "stream_budget_bytes",
        "times", "unbounded", "couple_sql", "abi_trace", "trunks", "ingest_one", "profile_ingest",
        "stack", "exclude_lps", "no_pin", NULL
    };
    static const char *const mcp_keys[] = {
        "host", "port", "origin", "http_port", "token_file", "endpoint", "ingest_logs", "ingest_runs",
        "code_source", "code_ingest", "code_bridge", "code_bridge_language",
        "code_bridge_concepts", "code_hub", "code_nodes", NULL
    };

    uint32_t db = lp_json_get(j, obj, "database");
    if (db != LP_JSON_NONE) {
        if (!lp_oscfg_check_object_keys(j, db, "database", db_keys, err, err_cap)) return false;
        char hostaddr[256] = "", sslmode[64] = "", sslrootcert[4096] = "", passfile[4096] = "";
        int64_t port = c->db_port, ctimeout = 0, pool = c->db_pool_size;
        if (!lp_oscfg_json_opt_str(j, db, "conninfo", c->conninfo, sizeof c->conninfo, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "host", c->db_host, sizeof c->db_host, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "hostaddr", hostaddr, sizeof hostaddr, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, db, "port", &port, 1, 65535, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "database", c->db_name, sizeof c->db_name, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "user", c->db_role, sizeof c->db_role, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "role", c->db_role, sizeof c->db_role, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "sslmode", sslmode, sizeof sslmode, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "sslrootcert", sslrootcert, sizeof sslrootcert, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "require_auth", c->db_auth, sizeof c->db_auth, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, db, "passfile", passfile, sizeof passfile, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, db, "connect_timeout", &ctimeout, 1, 3600, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, db, "pool_size", &pool, 1, INT_MAX, err, err_cap)) return false;
        if (lp_json_get(j, db, "pool_size") != LP_JSON_NONE) *pinned_mask |= PIN_DB_POOL_SIZE;
        c->db_port = (int)port;
        c->db_pool_size = (int)pool;
        if (lp_json_get(j, db, "conninfo") == LP_JSON_NONE && (c->db_host[0] || c->db_name[0] || c->db_role[0])) {
            lp_buf b = { 0 };
            char port_s[16] = "", t_s[16] = "";
            if (c->db_port > 0) snprintf(port_s, sizeof port_s, "%d", c->db_port);
            if (ctimeout > 0) snprintf(t_s, sizeof t_s, "%lld", (long long)ctimeout);
            lp_oscfg_libpq_append(&b, "host", c->db_host);
            lp_oscfg_libpq_append(&b, "port", port_s);
            lp_oscfg_libpq_append(&b, "dbname", c->db_name);
            lp_oscfg_libpq_append(&b, "user", c->db_role);
            lp_oscfg_libpq_append(&b, "hostaddr", hostaddr);
            lp_oscfg_libpq_append(&b, "sslmode", sslmode);
            lp_oscfg_libpq_append(&b, "sslrootcert", sslrootcert);
            lp_oscfg_libpq_append(&b, "connect_timeout", t_s);
            lp_oscfg_libpq_append(&b, "require_auth", c->db_auth);
            lp_oscfg_libpq_append(&b, "passfile", passfile);
            if (b.n) {
                lp_buf_byte(&b, 0);
                lp_oscfg_copy_str(c->conninfo, sizeof c->conninfo, (const char *)b.b);
            }
            lp_buf_free(&b);
        }
    }

    uint32_t paths = lp_json_get(j, obj, "paths");
    if (paths != LP_JSON_NONE) {
        if (!lp_oscfg_check_object_keys(j, paths, "paths", path_keys, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "release", c->release, sizeof c->release, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "tier0", c->tier0, sizeof c->tier0, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "flags", c->flags, sizeof c->flags, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "highway", c->highway, sizeof c->highway, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "chess", c->chess, sizeof c->chess, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "recipes", c->recipes, sizeof c->recipes, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "grammars", c->grammars, sizeof c->grammars, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "firmware", c->firmware, sizeof c->firmware, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "chess_firmware", c->chess_firmware, sizeof c->chess_firmware, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "manifest", c->manifest, sizeof c->manifest, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "ucd", c->ucd, sizeof c->ucd, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "syzygy", c->syzygy, sizeof c->syzygy, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "data", c->data, sizeof c->data, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "models", c->models, sizeof c->models, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "work", c->work, sizeof c->work, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "source", c->source, sizeof c->source, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, paths, "engine", c->engine, sizeof c->engine, true, err, err_cap)) return false;
    }

    uint32_t rt = lp_json_get(j, obj, "runtime");
    if (rt != LP_JSON_NONE) {
        if (!lp_oscfg_check_object_keys(j, rt, "runtime", rt_keys, err, err_cap)) return false;
        int64_t threads = c->threads, batch_mb = (int64_t)c->batch_mb, npm = (int64_t)c->nodes_per_mb;
        int64_t pgb = (int64_t)c->publish_grain_bytes, wsb = (int64_t)c->working_set_bytes;
        int64_t rwb = (int64_t)c->record_window_bytes, sbb = (int64_t)c->stream_budget_bytes;
        if (!lp_oscfg_json_opt_i64(j, rt, "threads", &threads, 0, 1024, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, rt, "isa", c->isa, sizeof c->isa, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, rt, "tier0_branches", c->tier0_branches, sizeof c->tier0_branches, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, rt, "highway_branches", c->highway_branches, sizeof c->highway_branches, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, rt, "batch_mb", &batch_mb, 0, 1048576, err, err_cap)) return false;
        if (lp_json_get(j, rt, "batch_mb") != LP_JSON_NONE) *pinned_mask |= PIN_BATCH_MB;
        if (!lp_oscfg_json_opt_i64(j, rt, "nodes_per_mb", &npm, 0, 100000000, err, err_cap)) return false;
        if (lp_json_get(j, rt, "nodes_per_mb") != LP_JSON_NONE) *pinned_mask |= PIN_NODES_PER_MB;
        if (!lp_oscfg_json_opt_i64(j, rt, "publish_grain_bytes", &pgb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "publish_grain_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_PUBLISH_GRAIN;
        if (!lp_oscfg_json_opt_i64(j, rt, "working_set_bytes", &wsb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "working_set_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_WORKING_SET;
        if (!lp_oscfg_json_opt_i64(j, rt, "record_window_bytes", &rwb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "record_window_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_RECORD_WINDOW;
        if (!lp_oscfg_json_opt_i64(j, rt, "stream_budget_bytes", &sbb, 0, INT64_MAX, err, err_cap)) return false;
        if (lp_json_get(j, rt, "stream_budget_bytes") != LP_JSON_NONE) *pinned_mask |= PIN_STREAM_BUDGET;
        if (!lp_oscfg_json_opt_bool(j, rt, "times", &c->times, err, err_cap)) return false;
        if (lp_json_get(j, rt, "times") != LP_JSON_NONE) *pinned_mask |= PIN_TIMES;
        if (!lp_oscfg_json_opt_bool(j, rt, "unbounded", &c->unbounded, err, err_cap)) return false;
        if (lp_json_get(j, rt, "unbounded") != LP_JSON_NONE) *pinned_mask |= PIN_UNBOUNDED;
        if (!lp_oscfg_json_opt_bool(j, rt, "couple_sql", &c->couple_sql, err, err_cap)) return false;
        if (lp_json_get(j, rt, "couple_sql") != LP_JSON_NONE) *pinned_mask |= PIN_COUPLE_SQL;
        if (!lp_oscfg_json_opt_bool(j, rt, "abi_trace", &c->abi_trace, err, err_cap)) return false;
        if (lp_json_get(j, rt, "abi_trace") != LP_JSON_NONE) *pinned_mask |= PIN_ABI_TRACE;
        if (!lp_oscfg_json_opt_bool(j, rt, "trunks", &c->trunks, err, err_cap)) return false;
        if (lp_json_get(j, rt, "trunks") != LP_JSON_NONE) *pinned_mask |= PIN_TRUNKS;
        if (!lp_oscfg_json_opt_bool(j, rt, "ingest_one", &c->ingest_one, err, err_cap)) return false;
        if (lp_json_get(j, rt, "ingest_one") != LP_JSON_NONE) *pinned_mask |= PIN_INGEST_ONE;
        if (!lp_oscfg_json_opt_bool(j, rt, "profile_ingest", &c->profile_ingest, err, err_cap)) return false;
        if (lp_json_get(j, rt, "profile_ingest") != LP_JSON_NONE) *pinned_mask |= PIN_PROFILE_ING;
        c->threads = (int)threads;
        c->batch_mb = (uint64_t)batch_mb;
        c->nodes_per_mb = (uint64_t)npm;
        c->publish_grain_bytes = (uint64_t)pgb;
        c->working_set_bytes = (uint64_t)wsb;
        c->record_window_bytes = (uint64_t)rwb;
        c->stream_budget_bytes = (uint64_t)sbb;
    }

    uint32_t mcp = lp_json_get(j, obj, "mcp");
    if (mcp != LP_JSON_NONE) {
        if (!lp_oscfg_check_object_keys(j, mcp, "mcp", mcp_keys, err, err_cap)) return false;
        int64_t mport = c->mcp_port, bconc = c->code_bridge_concepts, chub = c->code_hub, cnodes = c->code_nodes;
        if (!lp_oscfg_json_opt_str(j, mcp, "host", c->mcp_host, sizeof c->mcp_host, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, mcp, "port", &mport, 1, 65535, err, err_cap)) return false;
        if (lp_json_get(j, mcp, "token_file") != LP_JSON_NONE) {
            if (!lp_oscfg_json_opt_str(j, mcp, "token_file", c->mcp_token_file, sizeof c->mcp_token_file, true, err, err_cap)) return false;
            if (explicit_src && c->mcp_token_file[0]) c->mcp_token_explicit = 1;
        }
        if (!lp_oscfg_json_opt_str(j, mcp, "ingest_logs", c->mcp_ingest_logs, sizeof c->mcp_ingest_logs, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, mcp, "ingest_runs", c->mcp_ingest_runs, sizeof c->mcp_ingest_runs, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, mcp, "code_source", c->code_source, sizeof c->code_source, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_str(j, mcp, "code_ingest", c->code_ingest, sizeof c->code_ingest, true, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_bool(j, mcp, "code_bridge", &c->code_bridge, err, err_cap)) return false;
        if (lp_json_get(j, mcp, "code_bridge") != LP_JSON_NONE) *pinned_mask |= PIN_CODE_BRIDGE;
        if (!lp_oscfg_json_opt_str(j, mcp, "code_bridge_language", c->code_bridge_language, sizeof c->code_bridge_language, false, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, mcp, "code_bridge_concepts", &bconc, 1, 99, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, mcp, "code_hub", &chub, 1, INT64_MAX, err, err_cap)) return false;
        if (!lp_oscfg_json_opt_i64(j, mcp, "code_nodes", &cnodes, 1, INT64_MAX, err, err_cap)) return false;
        c->mcp_port = (int)mport;
        c->code_bridge_concepts = (int)bconc;
        c->code_hub = chub;
        c->code_nodes = cnodes;
    }

    uint32_t svc = lp_json_get(j, obj, "service");
    if (svc != LP_JSON_NONE && lp_json_kind(j, svc) != LP_JSON_OBJECT)
        return lp_oscfg_cfg_err(err, err_cap, "configuration 'service' section must be a JSON object");

    return true;
}

static bool load_modular_installation(const char *path, const lp_json *client_json, os_config_t *c,
                                      bool explicit_src, char *err, size_t err_cap) {
    size_t len = 0;
    char *txt = lp_oscfg_read_whole_file(path, &len);
    if (!txt) return lp_oscfg_cfg_err(err, err_cap, "cannot read installation configuration: %s", path);
    lp_json *j = lp_json_parse(txt, len);
    if (!j) { free(txt); return lp_oscfg_cfg_err(err, err_cap, "invalid JSON in %s", path); }
    const char *schema = lp_json_get_str(j, LP_JSON_ROOT, "schema", NULL);
    if (!schema || strcmp(schema, "laplace.modular-installation/v1")) {
        lp_json_free(j); free(txt);
        return lp_oscfg_cfg_err(err, err_cap, "unexpected schema in %s (expected laplace.modular-installation/v1)", path);
    }
    lp_oscfg_copy_path(c->installation_path, sizeof c->installation_path, path);

    const char *socket = lp_json_get_str(j, LP_JSON_ROOT, "socket", NULL);
    const char *db = lp_json_get_str(j, LP_JSON_ROOT, "database", NULL);
    const char *prefix = lp_json_get_str(j, LP_JSON_ROOT, "prefix", NULL);
    const char *release = lp_json_get_str(j, LP_JSON_ROOT, "release", NULL);
    const char *ucd = lp_json_get_str(j, LP_JSON_ROOT, "ucd", NULL);
    const char *bind = lp_json_get_str(j, LP_JSON_ROOT, "bind", NULL);
    const char *journal_db = lp_json_get_str(j, LP_JSON_ROOT, "journal_database", NULL);
    const char *journal_conn = lp_json_get_str(j, LP_JSON_ROOT, "journal_connection", NULL);
    const char *token_file = lp_json_get_str(j, LP_JSON_ROOT, "token_file", NULL);
    int64_t port = 5432, threads = 0, batch_mb = 0, http_port = 0;
    lp_json_get_i64(j, LP_JSON_ROOT, "port", &port);
    lp_json_get_i64(j, LP_JSON_ROOT, "threads", &threads);
    lp_json_get_i64(j, LP_JSON_ROOT, "batch_mb", &batch_mb);
    lp_json_get_i64(j, LP_JSON_ROOT, "http_port", &http_port);

    if (socket) lp_oscfg_copy_str(c->db_host, sizeof c->db_host, socket);
    if (port > 0) c->db_port = (int)port;
    if (db) lp_oscfg_copy_str(c->db_name, sizeof c->db_name, db);
    if (threads > 0) c->threads = (int)threads;
    if (batch_mb > 0) c->batch_mb = (uint64_t)batch_mb;
    if (ucd) lp_oscfg_copy_path(c->ucd, sizeof c->ucd, ucd);
    if (bind) lp_oscfg_copy_str(c->mcp_host, sizeof c->mcp_host, bind);
    if (http_port > 0) c->mcp_port = (int)http_port;
    if (journal_db && *journal_db) lp_oscfg_copy_str(c->journal_database, sizeof c->journal_database, journal_db);
    if (journal_conn && *journal_conn) lp_oscfg_copy_str(c->journal_conninfo, sizeof c->journal_conninfo, journal_conn);
    if (!client_json && explicit_src && token_file && *token_file) {
        lp_oscfg_copy_path(c->mcp_token_file, sizeof c->mcp_token_file, token_file);
        c->mcp_token_explicit = 1;
    }

    if (release && *release) lp_oscfg_copy_path(c->release, sizeof c->release, release);
    else if (prefix && *prefix) lp_oscfg_path_join(c->release, sizeof c->release, prefix, "current");

#ifndef _WIN32
    if (client_json && lp_oscfg_leased_root[0]) {
        char *base = prefix && *prefix ? realpath(prefix, NULL) : NULL;
        size_t len = base ? strlen(base) : 0;
        bool inside = len && !strncmp(lp_oscfg_leased_root, base, len) && lp_oscfg_leased_root[len] == '/';
        free(base);
        if (!inside || (release && *release && strcmp(lp_oscfg_leased_root, c->release))) {
            lp_json_free(j); free(txt);
            return lp_oscfg_cfg_err(err, err_cap, "client installation does not select the running package");
        }
        lp_oscfg_copy_path(c->release, sizeof c->release, lp_oscfg_leased_root);
    }
#endif

    if (c->release[0]) {
        lp_oscfg_path_join(c->tier0, sizeof c->tier0, c->release, "share/prepared/tier0.bin");
        lp_oscfg_path_join(c->flags, sizeof c->flags, c->release, "share/prepared/tier0.flags");
        lp_oscfg_path_join(c->highway, sizeof c->highway, c->release, "share/prepared/tier0.highway");
        lp_oscfg_path_join(c->chess, sizeof c->chess, c->release, "share/prepared/tier0.chess");
        lp_oscfg_path_join(c->recipes, sizeof c->recipes, c->release, "share/recipes");
        lp_oscfg_path_join(c->grammars, sizeof c->grammars, c->release, "share/grammars");
        lp_oscfg_path_join(c->manifest, sizeof c->manifest, c->release, "share/manifest");
        lp_oscfg_path_join(c->firmware, sizeof c->firmware, c->release, "share/firmware/program.firmware");
        lp_oscfg_path_join(c->chess_firmware, sizeof c->chess_firmware, c->release, "share/firmware/chess.firmware");
#ifdef _WIN32
        lp_oscfg_path_join(c->engine, sizeof c->engine, c->release, "bin/laplace.exe");
#else
        lp_oscfg_path_join(c->engine, sizeof c->engine, c->release, "bin/laplace");
#endif
    } else {
        const char *t0 = lp_json_get_str(j, LP_JSON_ROOT, "tier0", NULL);
        const char *fl = lp_json_get_str(j, LP_JSON_ROOT, "flags", NULL);
        const char *hw = lp_json_get_str(j, LP_JSON_ROOT, "highway", NULL);
        const char *gr = lp_json_get_str(j, LP_JSON_ROOT, "grammars", NULL);
        if (t0) lp_oscfg_copy_path(c->tier0, sizeof c->tier0, t0);
        if (fl) lp_oscfg_copy_path(c->flags, sizeof c->flags, fl);
        if (hw) lp_oscfg_copy_path(c->highway, sizeof c->highway, hw);
        if (gr) lp_oscfg_copy_path(c->grammars, sizeof c->grammars, gr);
    }

    const lp_json *cli = client_json;
    uint32_t cli_obj = LP_JSON_ROOT;
    if (!cli) {
        uint32_t op_cli = lp_json_get(j, LP_JSON_ROOT, "operator_client");
        if (op_cli != LP_JSON_NONE && lp_json_kind(j, op_cli) == LP_JSON_OBJECT) {
            cli = j;
            cli_obj = op_cli;
        }
    }

    if (cli) {
        const char *role = lp_json_get_str(cli, cli_obj, "role", NULL);
        const char *peer = lp_json_get_str(j, LP_JSON_ROOT, "role", NULL);
        if (client_json && (!role || !*role || (peer && !strcmp(role, peer)))) {
            lp_json_free(j); free(txt);
            return lp_oscfg_cfg_err(err, err_cap, "client requires its own database role");
        }
        const char *work = lp_json_get_str(cli, cli_obj, "work", NULL);
        const char *journal = lp_json_get_str(cli, cli_obj, "journal_database", NULL);
        if (journal) {
            if (!*journal || strlen(journal) >= sizeof c->journal_database) {
                lp_json_free(j); free(txt);
                return lp_oscfg_cfg_err(err, err_cap, "Invalid operator journal database name");
            }
            lp_oscfg_copy_str(c->journal_database, sizeof c->journal_database, journal);
        }
        const char *jconn = lp_json_get_str(cli, cli_obj, "journal_connection", NULL);
        if (jconn) {
            if (!*jconn || strlen(jconn) >= sizeof c->journal_conninfo) {
                lp_json_free(j); free(txt);
                return lp_oscfg_cfg_err(err, err_cap, "Invalid operator journal connection string");
            }
            lp_oscfg_copy_str(c->journal_conninfo, sizeof c->journal_conninfo, jconn);
        }
        const char *data = lp_json_get_str(cli, cli_obj, "data", NULL);
        const char *src = lp_json_get_str(cli, cli_obj, "source", NULL);
        const char *models = lp_json_get_str(cli, cli_obj, "models", NULL);
        if (role) lp_oscfg_copy_str(c->db_role, sizeof c->db_role, role);
        if (work) lp_oscfg_copy_path(c->work, sizeof c->work, work);
        if (data) lp_oscfg_copy_path(c->data, sizeof c->data, data);
        if (src) lp_oscfg_copy_path(c->source, sizeof c->source, src);
        if (models) lp_oscfg_copy_path(c->models, sizeof c->models, models);

        lp_buf b = { 0 };
        char port_s[16] = "";
        if (c->db_port > 0) snprintf(port_s, sizeof port_s, "%d", c->db_port);
        lp_oscfg_libpq_append(&b, "host", c->db_host);
        lp_oscfg_libpq_append(&b, "port", port_s);
        lp_oscfg_libpq_append(&b, "dbname", c->db_name);
        lp_oscfg_libpq_append(&b, "user", c->db_role);

        uint32_t conn_obj = lp_json_get(cli, cli_obj, "connection");
        if (conn_obj != LP_JSON_NONE && lp_json_kind(cli, conn_obj) == LP_JSON_OBJECT) {
            static const char *const allowed_conn[] = {
                "hostaddr", "sslmode", "sslrootcert", "passfile", "connect_timeout", "require_auth", NULL
            };
            if (!lp_oscfg_check_object_keys(cli, conn_obj, "connection", allowed_conn, err, err_cap)) {
                lp_buf_free(&b); lp_json_free(j); free(txt);
                return false;
            }
            const char *auth = lp_json_get_str(cli, conn_obj, "require_auth", NULL);
            if (auth) lp_oscfg_copy_str(c->db_auth, sizeof c->db_auth, auth);
#ifdef _WIN32
            const char *sslmode = lp_json_get_str(cli, conn_obj, "sslmode", NULL);
            if (auth && strcmp(auth, "sspi")) {
                lp_buf_free(&b); lp_json_free(j); free(txt);
                return lp_oscfg_cfg_err(err, err_cap, "explicit Windows client require_auth must be 'sspi'");
            }
            if (!sslmode || strcmp(sslmode, "verify-full")) {
                lp_buf_free(&b); lp_json_free(j); free(txt);
                return lp_oscfg_cfg_err(err, err_cap, "Windows network client requires sslmode='verify-full'");
            }
#endif
            for (uint32_t i = 0; i < lp_json_count(cli, conn_obj); i++) {
                const char *k = lp_json_key(cli, conn_obj, i);
                uint32_t vnode = lp_json_item(cli, conn_obj, i);
                if (lp_json_kind(cli, vnode) == LP_JSON_STRING) {
                    const char *sv = lp_json_string(cli, vnode, NULL);
                    lp_oscfg_libpq_append(&b, k, sv);
                } else if (lp_json_kind(cli, vnode) == LP_JSON_NUMBER) {
                    int64_t iv = 0;
                    if (lp_json_integer(cli, vnode, &iv)) {
                        char nbuf[32];
                        snprintf(nbuf, sizeof nbuf, "%lld", (long long)iv);
                        lp_oscfg_libpq_append(&b, k, nbuf);
                    }
                }
            }
        }
        if (b.n) {
            lp_buf_byte(&b, 0);
            lp_oscfg_copy_str(c->conninfo, sizeof c->conninfo, (const char *)b.b);
        }
        lp_buf_free(&b);
    } else {
        const char *conn_str = lp_json_get_str(j, LP_JSON_ROOT, "connection", NULL);
        const char *role = lp_json_get_str(j, LP_JSON_ROOT, "role", NULL);
        const char *state = lp_json_get_str(j, LP_JSON_ROOT, "state", NULL);
        if (role) lp_oscfg_copy_str(c->db_role, sizeof c->db_role, role);
        if (state && !c->work[0]) lp_oscfg_copy_path(c->work, sizeof c->work, state);
        if (conn_str && *conn_str) lp_oscfg_copy_str(c->conninfo, sizeof c->conninfo, conn_str);
    }

    lp_json_free(j);
    free(txt);
    return true;
}

bool lp_oscfg_load_json_config(const char *path, const char *profile_name, os_config_t *c,
                             bool explicit_src, uint32_t *pinned_mask, char *err, size_t err_cap) {
    size_t len = 0;
    char *txt = lp_oscfg_read_whole_file(path, &len);
    if (!txt) return lp_oscfg_cfg_err(err, err_cap, "cannot read configuration file: %s", path);
    lp_json *j = lp_json_parse(txt, len);
    if (!j || lp_json_kind(j, LP_JSON_ROOT) != LP_JSON_OBJECT) {
        if (j) lp_json_free(j);
        free(txt);
        return lp_oscfg_cfg_err(err, err_cap, "invalid JSON configuration: %s", path);
    }
    const char *schema = lp_json_get_str(j, LP_JSON_ROOT, "schema", NULL);
    if (!schema) {
        lp_json_free(j); free(txt);
        return lp_oscfg_cfg_err(err, err_cap, "configuration %s is missing required 'schema'", path);
    }
    lp_oscfg_copy_path(c->config_path, sizeof c->config_path, path);

    if (!strcmp(schema, "laplace.config/v1")) {
        static const char *const root_keys[] = {
            "schema", "default_profile", "database", "paths", "runtime", "mcp", "service", "profiles", NULL
        };
        if (!lp_oscfg_check_object_keys(j, LP_JSON_ROOT, "root", root_keys, err, err_cap)) {
            lp_json_free(j); free(txt); return false;
        }
        if (!apply_v1_scope(j, LP_JSON_ROOT, c, explicit_src, pinned_mask, err, err_cap)) {
            lp_json_free(j); free(txt); return false;
        }
        const char *want_prof = (profile_name && *profile_name) ? profile_name
            : (getenv("LAPLACE_PROFILE") && *getenv("LAPLACE_PROFILE")) ? getenv("LAPLACE_PROFILE")
            : lp_json_get_str(j, LP_JSON_ROOT, "default_profile", NULL);
        if (want_prof && *want_prof) {
            uint32_t profs = lp_json_get(j, LP_JSON_ROOT, "profiles");
            uint32_t prof = (profs != LP_JSON_NONE && lp_json_kind(j, profs) == LP_JSON_OBJECT)
                ? lp_json_get(j, profs, want_prof) : LP_JSON_NONE;
            if (prof == LP_JSON_NONE || lp_json_kind(j, prof) != LP_JSON_OBJECT) {
                lp_json_free(j); free(txt);
                return lp_oscfg_cfg_err(err, err_cap, "unknown profile '%s' in %s", want_prof, path);
            }
            static const char *const prof_keys[] = { "database", "paths", "runtime", "mcp", "service", NULL };
            if (!lp_oscfg_check_object_keys(j, prof, want_prof, prof_keys, err, err_cap) ||
                !apply_v1_scope(j, prof, c, explicit_src, pinned_mask, err, err_cap)) {
                lp_json_free(j); free(txt); return false;
            }
            lp_oscfg_copy_str(c->profile, sizeof c->profile, want_prof);
        }
        lp_json_free(j); free(txt);
        return true;
    }

    if (!strcmp(schema, "laplace.modular-client/v1")) {
        const char *inst = lp_json_get_str(j, LP_JSON_ROOT, "installation", NULL);
        if (!inst || !*inst) {
            lp_json_free(j); free(txt);
            return lp_oscfg_cfg_err(err, err_cap, "client configuration %s is missing 'installation'", path);
        }
        char inst_path[4096];
        lp_oscfg_copy_path(inst_path, sizeof inst_path, inst);
        bool ok = load_modular_installation(inst_path, j, c, explicit_src, err, err_cap);
        lp_json_free(j); free(txt);
        return ok;
    }

    if (!strcmp(schema, "laplace.modular-installation/v1")) {
        lp_json_free(j); free(txt);
        return load_modular_installation(path, NULL, c, explicit_src, err, err_cap);
    }

    lp_json_free(j); free(txt);
    return lp_oscfg_cfg_err(err, err_cap, "unsupported configuration schema '%s' in %s", schema, path);
}

