"""Exercise the distributed SQL with the mysql client in the regression runner's private server."""
from pathlib import Path
import re
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]


def check_mysql_migrations(client, env, directory):
    def sql(script, *, error=None, database="oi_schema_migration"):
        args = client + ["--batch", "--raw", "--skip-column-names", "--database=" + database]
        result = subprocess.run(args, input=script, env=env, capture_output=True, text=True,
                                encoding="utf-8", errors="replace", timeout=30)
        if error:
            if not result.returncode or error not in result.stdout + result.stderr:
                raise RuntimeError(f"expected mysql error {error}: {result.stdout} {result.stderr}")
        elif result.returncode:
            raise RuntimeError("mysql migration failed: " + result.stdout + result.stderr)
        return result.stdout.strip()

    def equal(actual, expected):
        if actual != expected:
            raise RuntimeError(f"mysql migration: expected {expected!r}, got {actual!r}")

    def export(schema, table="player"):
        project = directory / table
        project.mkdir(exist_ok=True)
        source = project / "schema.proto"
        source.write_text(schema, encoding="utf-8")
        subprocess.run([sys.executable, str(ROOT / "cbaselib/proto/proto_tool/main.py"),
                        "--mysql-script-dir=" + str(project / "sql"), "--data-only", str(project / "headers"),
                        "--", str(source)], env=env, check=True, timeout=30)
        return (project / "sql" / (table + ".sql")).read_text(encoding="utf-8")

    sql("CREATE DATABASE oi_schema_migration", database="oi_regression")
    strict = "rpcdata NullTest db { 0 [dbkey] uint32_t iId; 1 int32_t iValue; }"
    sql(export(strict, "nulltest"))
    sql("INSERT INTO nulltest VALUES(1,0)")
    relaxed = strict.replace("1 int32_t", "1 [nullable] int32_t").replace("}", "2 [nullable] string sLabel; }")
    migration = export(relaxed, "nulltest")
    sql(migration)
    sql(migration)
    equal(sql("SELECT iValue,sLabel IS NULL FROM nulltest"), "0\t1")
    sql("UPDATE nulltest SET iValue=NULL, sLabel=''")
    equal(sql("SELECT iValue IS NULL, LENGTH(sLabel) FROM nulltest"), "1\t0")
    sql("ALTER TABLE nulltest MODIFY sLabel LONGBLOB NOT NULL")
    sql(migration, error="nulltest: column sLabel differs from protocol")
    print("mysql nullable migration PASS: widen, add, replay, drift")

    # Widening with MODIFY must not silently change equality or remove custom attributes.
    strict = """rpcdata NullCase db {
        0 [dbkey] uint32_t iId;
        1 [dbtype VARCHAR 24] string sName;
        2 [dbjson] vector<int32_t> vJson;
        3 vector<int32_t> vBlob;
    }"""
    sql(export(strict, "nullcase"))
    sql("INSERT INTO nullcase(iId,sName) VALUES(1,'ABC')")
    sql("ALTER TABLE nullcase DEFAULT CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci")
    relaxed = strict.replace("1 [dbtype", "1 [nullable] [dbtype").replace("2 [dbjson]", "2 [nullable, dbjson]")
    relaxed = relaxed.replace("3 vector", "3 [nullable] vector").replace("}", "4 [nullable] int32_t iExtra; }")
    migration = export(relaxed, "nullcase")
    for attributes, reason in (
            ("COLLATE utf8mb4_bin NOT NULL", "custom collation utf8mb4_bin"),
            ("NOT NULL DEFAULT 'unlisted'", "custom default"),
            ("NOT NULL COMMENT 'exact'", "custom comment")):
        sql("ALTER TABLE nullcase MODIFY sName VARCHAR(24) " + attributes)
        before = sql("SHOW CREATE TABLE nullcase")
        sql(migration, error="nullcase: column sName has " + reason)
        equal(sql("SHOW CREATE TABLE nullcase"), before)
        equal(sql("SELECT HEX(sName) FROM nullcase"), "414243")
        if "COLLATE" in attributes:
            equal(sql("SELECT COUNT(*) FROM nullcase WHERE sName='abc'"), "0")
    sql("ALTER TABLE nullcase MODIFY sName VARCHAR(24) NOT NULL")
    sql(migration)
    sql(migration)
    equal(sql("SELECT HEX(sName),vJson,HEX(vBlob),iExtra IS NULL FROM nullcase"),
          "414243\t[]\t000000000400000000000000\t1")
    sql("INSERT INTO nullcase(iId) VALUES(2)")
    equal(sql("SELECT sName IS NULL,vJson IS NULL,vBlob IS NULL FROM nullcase WHERE iId=2"), "1\t1\t1")
    print("mysql nullable attributes PASS: collation, default, comment, atomic refusal, generated defaults and replay")

    original = """rpcdata Player db {
        0 [db zone, dbkey] uint32_t iZone;
        1 [db role, dbkey, autoincrement] uint64_t iRole;
        uniqueindex uq_role(iRole);
    }"""
    sql(export(original))
    equal(sql("INSERT INTO player(zone) VALUES (7); SELECT LAST_INSERT_ID();"), "1")
    sql("INSERT INTO player(zone, role) VALUES (8, 1)", error="uq_role")
    second = original.replace("uniqueindex", "2 [db coins] int32_t iCoins; index lookup(iZone,iCoins); uniqueindex")
    sql(export(second))
    sql("UPDATE player SET coins=42 WHERE role=1")
    third = second.replace("2 [db coins]", "3 [dbjson] vector<int32_t> vJson; 4 vector<uint32_t> vBlob; 2 [db coins]")
    latest = export(third)
    sql(latest)
    sql(latest)
    equal(sql("SELECT zone,role,vJson,HEX(vBlob),coins FROM player WHERE role=1"),
          "7\t1\t[]\t000000000400000000000000\t42")
    fields = "SELECT COLUMN_NAME FROM information_schema.COLUMNS WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME='player' ORDER BY ORDINAL_POSITION"
    equal(sql(fields), "zone\nrole\nvJson\nvBlob\ncoins")
    equal(sql("SELECT COLUMN_NAME FROM information_schema.STATISTICS WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME='player' AND INDEX_NAME='lookup' ORDER BY SEQ_IN_INDEX"), "zone\ncoins")
    upgraded = sql("SHOW CREATE TABLE player")
    # A fresh install from the latest script produces the same structure as the upgraded table.
    sql("CREATE DATABASE oi_schema_fresh")
    sql(latest, database="oi_schema_fresh")
    equal(re.sub(r" AUTO_INCREMENT=\d+", "", upgraded), sql("SHOW CREATE TABLE player", database="oi_schema_fresh"))
    # Missing additions stay absent after a schema mismatch. Verify the original row as well.
    sql("ALTER TABLE player DROP INDEX lookup, DROP COLUMN vJson, MODIFY coins BIGINT NOT NULL")
    sql(latest, error="column coins differs from protocol")
    equal(sql(fields), "zone\nrole\nvBlob\ncoins")
    sql("ALTER TABLE player MODIFY coins INT NOT NULL, DROP PRIMARY KEY, ADD PRIMARY KEY(role,zone)")
    sql(latest, error="primary key differs from protocol")
    equal(sql("SELECT zone,role,coins FROM player"), "7\t1\t42")
    sql("ALTER TABLE player DROP PRIMARY KEY, ADD PRIMARY KEY(zone,role), ADD UNIQUE INDEX lookup(coins,zone)")
    sql(latest, error="index lookup differs from protocol")
    equal(sql(fields), "zone\nrole\nvBlob\ncoins")
    # A new unique index must reject existing duplicate data without partially adding columns.
    sql("ALTER TABLE player DROP INDEX lookup")
    sql("INSERT INTO player(zone,coins) VALUES (7,42)")
    next_version = third.replace("uniqueindex uq_role", "uniqueindex uq_coins(iCoins); uniqueindex uq_role")
    sql(export(next_version), error="Duplicate entry")
    equal(sql(fields), "zone\nrole\nvBlob\ncoins")
    equal(sql("SELECT COUNT(*) FROM player WHERE coins=42"), "2")

    wide = """rpcdata WideText db {
        0 [dbkey] uint32_t iId;
        1 [dbtype VARCHAR 16380] string sName;
    }"""
    sql(export(wide, "widetext"))
    equal(sql("SELECT CHARACTER_MAXIMUM_LENGTH, CHARACTER_SET_NAME FROM information_schema.COLUMNS "
              "WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME='widetext' AND COLUMN_NAME='sName'"), "16380\tutf8mb4")
    # Same VARCHAR length, incompatible character set. Refuse before adding a new column or converting data.
    sql("INSERT INTO widetext VALUES (1,'original'); "
        "ALTER TABLE widetext MODIFY sName VARCHAR(16380) CHARACTER SET latin1 NOT NULL")
    evolved = wide.replace("}", "2 [dbtype VARBINARY 4] string sRaw; }")
    migration = export(evolved, "widetext")
    sql(migration, error="widetext: column sName expects utf8mb4, found latin1")
    inspect = ("SELECT COLUMN_NAME,IFNULL(CHARACTER_SET_NAME,'binary') FROM information_schema.COLUMNS "
               "WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME='widetext' ORDER BY ORDINAL_POSITION")
    equal(sql(inspect), "iId\tbinary\nsName\tlatin1")
    equal(sql("SELECT sName FROM widetext"), "original")
    sql("ALTER TABLE widetext MODIFY sName VARCHAR(16380) CHARACTER SET utf8mb4 NOT NULL, DEFAULT CHARACTER SET latin1")
    sql(migration, error="widetext: expected utf8mb4 table default")
    equal(sql(inspect), "iId\tbinary\nsName\tutf8mb4")
    sql("ALTER TABLE widetext DEFAULT CHARACTER SET utf8mb4")
    sql(migration)
    sql(migration)
    sql("INSERT INTO widetext VALUES (2,CONVERT(X'E4B8AD' USING utf8mb4),X'00FF')")
    equal(sql("SELECT HEX(sName),HEX(sRaw) FROM widetext WHERE iId=2"), "E4B8AD\t00FF")
    print("mysql charset PASS: column drift, table default, no partial ALTER, utf8mb4 and binary round-trip", flush=True)

    # Import the actual application and framework deliverables, including their complete type mappings.
    for file in ("dbsample.sql", "framework/oi_service_instance.sql"):
        script = (ROOT / "module/mysql_script" / file).read_text(encoding="utf-8")
        sql(script)
        sql(script)
    print("mysql migration PASS: versions, fresh install, replay, indexes, primary key, auto increment, drift and atomic ALTER", flush=True)
