/* Unit tests for unified native configuration (os_config_init, laplace.config/v1,
 * modular client/installation JSON, bare dbname merging, and in-memory cache hooks). */
#include "laplace/os.h"
#include "laplace/perfcache.h"
#include "check.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); exit(1); }
    fwrite(text, 1, strlen(text), f);
    fclose(f);
}

static void unset_var(const char *name) {
#ifdef _WIN32
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

int main(void) {
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";

    char dir[1024];
    int len = snprintf(dir, sizeof dir, "%s/lp_cfg_test_%llu", tmp, (unsigned long long)os_monotonic_ns());
    if (len < 0 || (size_t)len >= sizeof dir) return 1;
    os_slashes(dir);
    if (mkdir(dir, 0700) != 0) { perror(dir); return 1; }

    /* Isolate from host machine.env / ambient vars */
    char absent_me[1200];
    snprintf(absent_me, sizeof absent_me, "%s/absent.env", dir);
    setenv("LAPLACE_MACHINE_ENV", absent_me, 1);
    unset_var("LAPLACE_CONFIG");
    unset_var("LAPLACE_CLIENT_CONFIG");
    unset_var("LAPLACE_CONNINFO");
    unset_var("LAPLACE_TIER0");
    unset_var("LAPLACE_HIGHWAY");
    unset_var("LAPLACE_CHESS");
    unset_var("LAPLACE_DATA");
    unset_var("LAPLACE_DB_POOL_SIZE");
    unset_var("LAPLACE_COUPLE_SQL");

    /* 1. Missing explicit config fails loud */
    char err[256] = "";
    char missing[1200];
    snprintf(missing, sizeof missing, "%s/does-not-exist.json", dir);
    CHECK(!os_config_init(missing, NULL, err, sizeof err) && err[0] != 0, "missing explicit config must fail loud");

    /* 2. Unknown key in laplace.config/v1 fails loud */
    char bad_cfg[1200];
    snprintf(bad_cfg, sizeof bad_cfg, "%s/bad.json", dir);
    write_text(bad_cfg, "{\"schema\":\"laplace.config/v1\",\"bogus_key\":123}");
    err[0] = 0;
    CHECK(!os_config_init(bad_cfg, NULL, err, sizeof err) && strstr(err, "bogus_key"), "unknown key must fail loud");
    write_text(bad_cfg, "{\"schema\":\"laplace.config/v1\",\"runtime\":{\"couple_sql\":false}}");
    CHECK(!os_config_init(bad_cfg, NULL, err, sizeof err) && strstr(err, "couple_sql"), "retired holder route rejected");
    setenv("LAPLACE_COUPLE_SQL", "0", 1);
    CHECK(!os_config_init(NULL, NULL, err, sizeof err) && strstr(err, "LAPLACE_COUPLE_SQL"), "retired environment route rejected");
    write_text(bad_cfg, "{\"schema\":\"laplace.config/v1\",\"runtime\":{\"couple_sql\":true}}");
    CHECK(os_config_init(bad_cfg, NULL, err, sizeof err) && os_config()->couple_sql, "explicit canonical route beats environment");
    unset_var("LAPLACE_COUPLE_SQL");

    /* 3. Valid laplace.config/v1 with profile override + in-memory cache slots */
    char v1_cfg[1200];
    snprintf(v1_cfg, sizeof v1_cfg, "%s/laplace.json", dir);
    write_text(v1_cfg,
        "{\n"
        "  \"schema\": \"laplace.config/v1\",\n"
        "  \"default_profile\": \"dev\",\n"
        "  \"database\": { \"host\": \"db.local\", \"port\": 5432, \"database\": \"laplace\", \"user\": \"op\", \"pool_size\": 6 },\n"
        "  \"paths\": { \"tier0\": \"/opt/t0/tier0.bin\", \"data\": \"/opt/data\", \"recipes\": \"/opt/recipes\" },\n"
        "  \"runtime\": { \"batch_mb\": 512, \"times\": true },\n"
        "  \"profiles\": {\n"
        "    \"dev\": { \"database\": { \"database\": \"laplace_dev\" }, \"paths\": { \"highway\": \"/opt/t0/custom.highway\" } }\n"
        "  }\n"
        "}\n");
    setenv("LAPLACE_TIER0", "/env/should/lose/to/explicit.bin", 1);
    CHECK(os_config_init(v1_cfg, NULL, err, sizeof err), "valid laplace.config/v1 loads");
    const os_config_t *c = os_config();
    CHECK(c->couple_sql, "canonical SQL coupling is the default");
    CHECK(!strcmp(c->profile, "dev"), "default_profile applied");
    CHECK(strstr(c->conninfo, "dbname='laplace_dev'") != NULL, "profile database override applied");
    CHECK(c->db_pool_size == 6 && c->batch_mb == 512 && c->times == 1, "runtime/db dials loaded");
    CHECK(!strcmp(lp_tier0_path(), "/opt/t0/tier0.bin"), "explicit config overrides ambient LAPLACE_TIER0");
    CHECK(!strcmp(lp_highway_path(), "/opt/t0/custom.highway"), "profile highway path overrides sibling");
    char chess_buf[4096];
    CHECK(!strcmp(lp_perfcache_beside_tier0("LAPLACE_CHESS", ".chess", chess_buf, sizeof chess_buf), "/opt/t0/tier0.chess"),
          "chess perfcache derives beside configured tier0");
    CHECK(!strcmp(os_config_var("LAPLACE_DATA"), "/opt/data"), "os_config_var returns configured LAPLACE_DATA");

    /* 4. Bare dbname merge preserves host/port/user/options */
    char merged[4096];
    os_config_resolve_conninfo("laplace_scratch", merged, sizeof merged);
    CHECK(strstr(merged, "host='db.local'") && strstr(merged, "dbname='laplace_scratch'") && !strstr(merged, "laplace_dev"),
          "bare dbname merges cleanly onto configured conninfo");
    os_config_resolve_conninfo("host=other dbname=x", merged, sizeof merged);
    CHECK(!strcmp(merged, "host=other dbname=x"), "full conninfo passes through verbatim");

    /* 5. Modular client.json + installation.json */
    char inst_cfg[1200], cli_cfg[1200], inst_body[2048], cli_body[2048];
    snprintf(inst_cfg, sizeof inst_cfg, "%s/installation.json", dir);
    snprintf(cli_cfg, sizeof cli_cfg, "%s/client.json", dir);
    snprintf(inst_body, sizeof inst_body,
        "{\"schema\":\"laplace.modular-installation/v1\",\"host\":\"testhost\",\"prefix\":\"%s\","
        "\"release\":\"%s/rel\",\"socket\":\"TEST-HOST\",\"port\":5433,\"database\":\"laplace\","
        "\"threads\":8,\"batch_mb\":2048,\"ucd\":\"%s/ucd\"}", dir, dir, dir);
    snprintf(cli_body, sizeof cli_body,
        "{\"schema\":\"laplace.modular-client/v1\",\"installation\":\"%s\",\"role\":\"ahart\","
        "\"work\":\"%s/work\",\"data\":\"%s/data\",\"connection\":{\"hostaddr\":\"127.0.0.1\","
        "\"sslmode\":\"verify-full\",\"sslrootcert\":\"%s/ca.pem\",\"connect_timeout\":10}}",
        inst_cfg, dir, dir, dir);
    write_text(inst_cfg, inst_body);
    write_text(cli_cfg, cli_body);
    unset_var("LAPLACE_TIER0");
    CHECK(os_config_init(cli_cfg, NULL, err, sizeof err), "modular client.json + installation.json loads");
    c = os_config();
    CHECK(!strcmp(c->db_host, "TEST-HOST") && c->db_port == 5433 && !strcmp(c->db_role, "ahart"),
          "modular client fields parsed");
    CHECK(strstr(c->conninfo, "sslmode='verify-full'") && strstr(c->conninfo, "hostaddr='127.0.0.1'"),
          "modular libpq conninfo constructed");

    /* 6. Shared laplace.config/v1 with 'service' object accepted; non-object 'service' rejected */
    unset_var("LAPLACE_PROFILE");
    char svc_cfg[1200], bad_svc_cfg[1200];
    snprintf(svc_cfg, sizeof svc_cfg, "%s/service.json", dir);
    snprintf(bad_svc_cfg, sizeof bad_svc_cfg, "%s/bad-service.json", dir);
    write_text(svc_cfg,
        "{\"schema\":\"laplace.config/v1\",\"database\":{\"host\":\"db.svc\",\"database\":\"laplace\"},"
        "\"service\":{\"port\":5187,\"auth_mode\":\"header\"}}");
    write_text(bad_svc_cfg,
        "{\"schema\":\"laplace.config/v1\",\"service\":\"not-an-object\"}");
    CHECK(os_config_init(svc_cfg, NULL, err, sizeof err), "laplace.config/v1 with service object loads");
    CHECK(!os_config_init(bad_svc_cfg, NULL, err, sizeof err), "non-object service section fails loud");

    /* 7. Explicit --config boolean false and numeric fields override ambient env vars */
    char pin_cfg[1200];
    snprintf(pin_cfg, sizeof pin_cfg, "%s/pinned.json", dir);
    write_text(pin_cfg,
        "{\"schema\":\"laplace.config/v1\","
        "\"database\":{\"host\":\"db.pin\",\"database\":\"laplace\",\"pool_size\":3},"
        "\"runtime\":{\"times\":false,\"working_set_bytes\":123456,\"exclude_lps\":\"0,1\",\"no_pin\":true}}");
    setenv("LAPLACE_TIMES", "1", 1);
    setenv("LAPLACE_DB_POOL_SIZE", "99", 1);
    setenv("LAPLACE_WORKING_SET_BYTES", "999", 1);
    CHECK(os_config_init(pin_cfg, NULL, err, sizeof err), "pinned explicit config loads");
    c = os_config();
    CHECK(c->times == 0, "explicit runtime.times=false beats ambient LAPLACE_TIMES=1");
    CHECK(c->db_pool_size == 3, "explicit database.pool_size beats ambient LAPLACE_DB_POOL_SIZE");
    CHECK(c->working_set_bytes == 123456, "explicit working_set_bytes beats ambient LAPLACE_WORKING_SET_BYTES");
    unset_var("LAPLACE_CONFIG");
    CHECK(os_config_init(NULL, NULL, err, sizeof err) && os_config()->db_pool_size == 99, "unclipped environment pool");
    const char *invalid_pool[] = {"0","-1","2x","4294967298","9999999999999999999999999"};
    for (size_t i = 0; i < sizeof invalid_pool/sizeof *invalid_pool; ++i) {
        setenv("LAPLACE_DB_POOL_SIZE", invalid_pool[i], 1);
        CHECK(!os_config_init(NULL, NULL, err, sizeof err) && strstr(err, "LAPLACE_DB_POOL_SIZE"), "reject invalid pool");
    }
    unset_var("LAPLACE_TIMES");
    unset_var("LAPLACE_DB_POOL_SIZE");
    unset_var("LAPLACE_WORKING_SET_BYTES");

    remove(bad_cfg); remove(v1_cfg); remove(inst_cfg); remove(cli_cfg); remove(svc_cfg); remove(bad_svc_cfg); remove(pin_cfg);
#ifdef _WIN32
    _rmdir(dir);
#else
    rmdir(dir);
#endif
    DONE("test_os_config");
}
