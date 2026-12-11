"""Compare the actual bound and exported executions in two fresh copies of the test schema."""
import collections
import hashlib
import json
import re
import subprocess


EXPORT_ROWS = ("CREATE TABLE oi_export_check (id BIGINT PRIMARY KEY, sName VARBINARY(64));\n"
               "INSERT INTO oi_export_check VALUES (19,'other'),(23,'a?''b'),(29,'a?''b'),"
               "(31,X'610062FF'),(37,X'610062'),(41,X'610062FE');\n")


def load_trace(path):
    with path.open(encoding="utf-8") as file:
        records = [json.loads(line) for line in file]
    if not records:
        raise RuntimeError("empty MySQL statement trace")
    return records


def final_tables(client, env):
    def query(sql):
        return subprocess.run(client + ["--batch", "--raw", "--skip-column-names", "oi_regression"],
                              input=sql.encode(), capture_output=True, env=env, check=True, timeout=30
                              ).stdout.splitlines()

    columns = collections.defaultdict(list)
    for line in query("SELECT TABLE_NAME,COLUMN_NAME,DATA_TYPE FROM information_schema.COLUMNS "
                      "WHERE TABLE_SCHEMA=DATABASE() ORDER BY TABLE_NAME,ORDINAL_POSITION"):
        table, column, kind = line.decode().split("\t")
        quoted = "`" + column.replace("`", "``") + "`"
        value = f"CAST({quoted} AS DOUBLE)" if kind == "float" else quoted
        columns[table].append((column, kind, f"HEX(CAST({value} AS BINARY))"))
    tables = {}
    for table, fields in columns.items():
        quoted = "`" + table.replace("`", "``") + "`"
        projection = ",".join(field[2] for field in fields)
        # HEX makes tabs, NUL and newlines unambiguous; SQL NULL prints as NULL.
        tables[table] = ([field[:2] for field in fields], sorted(query(f"SELECT {projection} FROM {quoted}")))
    return tables


def prepare_replay(client, env, records):
    procedures = {}
    for record in records:
        if record["sql"].startswith(("SELECT ", "EXPLAIN ")):
            lines = [line for line in record["script"].splitlines() if line.startswith("EXECUTE ")]
            if len(lines) != 1 or not lines[0].endswith(";"):
                raise RuntimeError("expected one complete EXECUTE in exported query")
            arity = len(record["parameters"])
            if procedures.setdefault(arity, lines[0]) != lines[0]:
                raise RuntimeError("exported EXECUTE parameter order varies for the same arity")
    # This schema belongs to the temporary mysqld created by run_mysql_regression.
    setup = "DROP DATABASE oi_regression;\nCREATE DATABASE oi_regression;\nUSE oi_regression;\n" + EXPORT_ROWS
    for arity, execute in sorted(procedures.items()):
        setup += f"CREATE PROCEDURE oi_replay_{arity}() {execute}\n"
    subprocess.run(client, input=setup, text=True, env=env, check=True, timeout=30)


def row_image(rows):
    return sorted(json.dumps(row, sort_keys=True, separators=(",", ":")) for row in rows)


def step_results(records):
    steps = collections.defaultdict(list)
    session_ids = {}
    waits = []
    writes = 0
    for record in records:
        sql = record["sql"]
        rows = record.get("rows", [])
        # Session IDs are allocated by mysqld. Preserve identity/reuse across steps.
        session_probe = re.fullmatch(r"SELECT CONNECTION_ID\(\)(?: AS (\w+))?", sql, re.IGNORECASE)
        if session_probe:
            column = session_probe.group(1) or "CONNECTION_ID()"
            if record["code"] or len(rows) != 1 or set(rows[0]) != {column}:
                raise RuntimeError("physical session ID query failed")
            value = rows[0][column]
            if not value or int(bytes.fromhex(value)) <= 0:
                raise RuntimeError("invalid physical session ID")
            rows = [{column: session_ids.setdefault(value, len(session_ids) + 1)}]
        if "FROM performance_schema.data_lock_waits" in sql:
            if record["code"] or len(rows) != 1:
                raise RuntimeError("lock waiter observation failed")
            count = int(bytes.fromhex(rows[0]["n"]))
            if count not in (0, 1, 2):
                raise RuntimeError(f"unexpected number of lock waiters: {count}")
            if count == 2:
                waits.append(count)
            continue
        outcome = {k: record[k] for k in ("code", "stage", "native", "affected", "insert_id") if k in record}
        if sql.endswith("/* scope-exit probe */") and record.get("native") == 3572:
            # Each failed NOWAIT must be the expected lock conflict. The number of
            # polls before scope-exit rollback completes depends on scheduling.
            if record["stage"] != "execute" or not record["code"]:
                raise RuntimeError("invalid scope-exit lock probe outcome")
            continue
        if "rows" in record:
            outcome["rows"] = rows if "ORDER BY" in sql.upper() else row_image(rows)
        if "table" in record:
            outcome["table"] = row_image(record["table"])
            writes += 1
        key = (sql, tuple(tuple(param) for param in record["parameters"]))
        outcome["script"] = record["script"]
        steps[key].append(outcome)
    return steps, waits, writes


def compare_replay(native, replay):
    expected, waits, writes = step_results(native)
    actual, replay_waits, replay_writes = step_results(replay)
    if waits != [2, 2] or replay_waits != waits:
        raise RuntimeError("both lock scenarios must reach two waiters on each path")
    if not writes or writes != replay_writes:
        raise RuntimeError(f"write image count differs: {writes}/{replay_writes}")
    for key in dict.fromkeys([*expected, *actual]):
        left, right = expected.get(key, []), actual.get(key, [])
        if left != right:
            # Expose the operation, step and differing field without dumping fixture values.
            index = next((i for i, (a, b) in enumerate(zip(left, right)) if a != b), min(len(left), len(right)))
            fields = "count"
            if index < min(len(left), len(right)):
                fields = ",".join(k for k in left[index].keys() | right[index].keys()
                                  if left[index].get(k) != right[index].get(k))
            tag = hashlib.sha256(json.dumps(key).encode()).hexdigest()[:12]
            shape = re.sub(r"'[^']*'", "?", key[0])[:180]
            raise RuntimeError(f"MySQL script mismatch {tag} {shape}, step {index + 1}, "
                               f"fields {fields}, occurrences {len(left)}/{len(right)}")
    print(f"mysql SQL equivalence PASS: {sum(map(len, expected.values()))} statement outcomes, "
          f"{writes} full post-write table images, two contention gates", flush=True)
