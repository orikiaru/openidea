"""Run the MySQL regression against an isolated, temporary local instance."""

import argparse
import os
from pathlib import Path
import socket
import shutil
import subprocess
import sys
import tempfile
import time

from test_process_owner import write_owner, record_process, windows_birth, terminate_verified
from textio import use_utf8_children
from regression.cases import normalize_case_name
from mysql_migration_checks import check_mysql_migrations
from mysql_script_checks import EXPORT_ROWS, compare_replay, final_tables, load_trace, prepare_replay


REPO = Path(__file__).resolve().parents[1]


class EnvironmentBlocked(RuntimeError):
    pass


def executable(value, name):
    path = Path(value).expanduser().resolve()
    if not path.is_file():
        raise EnvironmentBlocked(f"{name} not found: {path}")
    return path


def quoted_path(path):
    # Forward slashes work in MySQL option files on Windows as well as Unix.
    if '"' in path.as_posix():
        raise ValueError("MySQL option path contains a quote")
    return '"' + path.as_posix() + '"'


def main():
    use_utf8_children()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", type=normalize_case_name, choices=("mysql", "mysql-wake"),
                        metavar="test-mysql|test-mysql-wake", default="mysql")
    parser.add_argument("--mysqld", help="mysqld executable in a persistent installation")
    parser.add_argument("--mysql", help="mysql client executable; defaults to the mysqld directory, then PATH")
    parser.add_argument("--bin-dir", type=Path, default=REPO / "deploy" / "bin")
    parser.add_argument("--artifacts", type=Path)
    parser.add_argument("--port-offset", type=int, default=0)
    args = parser.parse_args()
    if not args.mysqld:
        raise EnvironmentBlocked("--mysqld is required; install MySQL in a persistent directory")
    mysqld = executable(args.mysqld, "mysqld")
    sibling = mysqld.with_name("mysql.exe" if os.name == "nt" else "mysql")
    # 发行版包把 mysqld 放在 sbin、客户端放在 bin，同目录没有就用 PATH 里的。
    mysql = executable(args.mysql or (sibling if sibling.is_file() else shutil.which("mysql") or sibling), "mysql client")
    env = os.environ.copy()
    env.pop("MYSQL_PWD", None)
    # Keep caller-provided SDK paths intact, adding the installation bin directory.
    env["PATH"] = str(mysqld.parent) + os.pathsep + env.get("PATH", "")
    if os.name != "nt":
        env["LD_LIBRARY_PATH"] = env.get("LD_LIBRARY_PATH", "")

    with tempfile.TemporaryDirectory(prefix="oi-regression-p%d-mysql-" % args.port_offset) as temporary:
        root = Path(temporary)
        write_owner(root, REPO, args.port_offset)
        data = root / "data"
        data.mkdir()
        # 发行版包编译进的默认导入导出目录（/var/lib/mysql-files）可能不存在，不存在 mysqld 拒绝启动。
        files = root / "files"
        files.mkdir(mode=0o700)
        # --no-defaults 仍会读 ~/.mylogin.cnf；8.0 客户端没有 --no-login-paths，改为指向不存在的文件。
        env["MYSQL_TEST_LOGIN_FILE"] = str(root / "no-login.cnf")
        config = root / "my.cnf"
        log = root / "mysqld.log"
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        config.write_text("[mysqld]\n" +
                          "basedir=" + quoted_path(mysqld.parent.parent) + "\n" +
                          "datadir=" + quoted_path(data) + "\n" +
                          "socket=" + quoted_path(root / "mysql.sock") + "\n" +
                          "pid-file=" + quoted_path(root / "mysqld.pid") + "\n" +
                          "log-error=" + quoted_path(log) + "\n" +
                          "secure-file-priv=" + quoted_path(files) + "\n" +
                          "mysqlx=0\nperformance_schema=ON\nbind-address=127.0.0.1\nport=" + str(port) + "\n", encoding="utf-8")
        server_args = [str(mysqld), "--defaults-file=" + str(config)]
        if os.name != "nt" and hasattr(os, "geteuid") and os.geteuid() == 0:
            server_args.append("--user=root")
        try:
            subprocess.run(server_args + ["--initialize-insecure", "--skip-networking"],
                           env=env, check=True, timeout=120)
        except (OSError, subprocess.SubprocessError):
            if args.artifacts and log.exists():
                args.artifacts.mkdir(parents=True, exist_ok=True)
                shutil.copy2(log, args.artifacts / "mysql-initialize.log")
            raise
        if log.exists():
            log.unlink()
        process = None
        child_identity = None
        try:
            process = subprocess.Popen(server_args, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            record_process(root, process)
            deadline = time.monotonic() + 60
            while True:
                if process.poll() is not None:
                    details = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
                    raise RuntimeError(f"owned mysqld exited during startup ({process.returncode}):\n{details}")
                details = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
                if "ready for connections" in details.lower():
                    if os.name == "nt":
                        pid = int((root / "mysqld.pid").read_text().strip())
                        if pid != process.pid:
                            class OwnedProcess:
                                def __init__(self, pid):
                                    self.pid = pid
                                def poll(self):
                                    return None
                            child_identity = (pid, windows_birth(pid))
                            record_process(root, OwnedProcess(pid))
                    break
                if time.monotonic() >= deadline:
                    raise RuntimeError("owned mysqld startup timed out:\n" + details)
                time.sleep(0.1)
            client = [str(mysql), "--no-defaults", "--protocol=tcp", "--host=127.0.0.1",
                      "--port=" + str(port), "--user=root", "--execute=CREATE DATABASE oi_regression"]
            subprocess.run(client, env=env, check=True, timeout=30)
            env.update(OI_TEST_MYSQL_HOST="127.0.0.1", OI_TEST_MYSQL_PORT=str(port),
                       OI_TEST_MYSQL_USER="root", OI_TEST_MYSQL_PASSWORD="", OI_TEST_MYSQL_DATABASE="oi_regression")
            env["OI_TEST_MYSQL_CLIENT"] = str(mysql)
            # The default table name is fixed. Only exercise it in this disposable schema.
            env["OI_TEST_MYSQL_ISOLATED"] = "1"
            if args.case == "mysql":
                # Read-only peer schema shared by the bound and replay runs in this private instance.
                subprocess.run(client[:-1], input=(
                    "CREATE DATABASE oi_query_peer;\n"
                    "CREATE TABLE oi_query_peer.names (id BIGINT PRIMARY KEY, sName VARBINARY(64) NULL);\n"
                    "INSERT INTO oi_query_peer.names VALUES (6101, 'peer'), (6102, NULL), (6103, '');\n"
                ), text=True, env=env, check=True, timeout=30)
                check_mysql_migrations(client[:-1], env, root)
                script_file = root / "query-export.sql"
                env["OI_TEST_MYSQL_EXPORT_FILE"] = str(script_file)
                native_trace = root / "bound.jsonl"
                env.pop("OI_TEST_MYSQL_SCRIPT_REPLAY", None)
                env["OI_TEST_MYSQL_SCRIPT_TRACE"] = str(native_trace)
                subprocess.run(client[:-1] + ["oi_regression"], input=EXPORT_ROWS, text=True, env=env, check=True)
            command = [sys.executable, str(REPO / "tools" / "run_regressions.py"), "--case", args.case,
                       "--bin-dir", str(args.bin_dir), "--port-offset", str(args.port_offset)]
            if args.artifacts:
                command += ["--artifacts", str(args.artifacts)]
            # 保持绑定但不监听，拒连用例不会连到恰好占用同一端口的服务。
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as refused:
                refused.bind(("127.0.0.1", 0))
                env["OI_TEST_DB_REFUSED_PORT"] = str(refused.getsockname()[1])
                code = subprocess.run(command, cwd=REPO, env=env, check=False).returncode
                if code == 0 and args.case == "mysql":
                    baseline = load_trace(native_trace)
                    expected_tables = final_tables(client[:-1], env)
                    prepare_replay(client[:-1], env, baseline)
                    replay_trace = root / "replay.jsonl"
                    replay_env = dict(env, OI_TEST_MYSQL_SCRIPT_TRACE=str(replay_trace), OI_TEST_MYSQL_SCRIPT_REPLAY="1")
                    replay_command = command.copy()
                    if args.artifacts:
                        replay_command[-1] = str(args.artifacts / "script-replay")
                    code = subprocess.run(replay_command, cwd=REPO, env=replay_env, check=False).returncode
                    if code == 0:
                        compare_replay(baseline, load_trace(replay_trace))
                        replay_tables = final_tables(client[:-1], env)
                        if expected_tables != replay_tables:
                            changed = [name for name in expected_tables.keys() | replay_tables.keys()
                                       if expected_tables.get(name) != replay_tables.get(name)]
                            raise RuntimeError(f"MySQL final table contents differ: {sorted(changed)}")
                        print(f"mysql final tables PASS: {len(replay_tables)} tables compared", flush=True)
            if code != 0:
                return code
            if args.case == "mysql-wake":
                return 0
            script = script_file.read_text(encoding="utf-8")
            expected = ["23", "31", "?\t61275C3F00\t61275C3F00\t1\t-9223372036854775808\t18446744073709551615\t1\t1", "42", "4F27427269656E3B202333"]
            for mode in ("", "NO_BACKSLASH_ESCAPES"):
                replay = subprocess.run(client[:-1] + ["--batch", "--skip-column-names", "--raw", "oi_regression"],
                                        input=f"SET SESSION sql_mode='{mode}';\n" + script, text=True,
                                        encoding="utf-8", capture_output=True, env=env, timeout=30, check=True)
                if replay.stdout.splitlines() != expected:
                    raise RuntimeError(f"MySQL exported SQL replay mismatch ({mode!r}): {replay.stdout!r}")
            print("mysql SQL export CLI PASS: generated page, non-UTF-8 row 31, typed parameters, quoted identifier and value, both escaping modes", flush=True)
            pool = [sys.executable, str(REPO / "tools" / "run_regressions.py"), "--case", "registry-static",
                    "--bin-dir", str(args.bin_dir), "--port-offset", str(args.port_offset)]
            if args.artifacts:
                pool += ["--artifacts", str(args.artifacts / "static-route")]
            return subprocess.run(pool, cwd=REPO, env=env, check=False).returncode
        finally:
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=20)
            if child_identity is not None:
                try:
                    terminate_verified(*child_identity)
                except OSError as error:
                    if getattr(error, "winerror", None) not in (87, 1168):
                        raise
                deadline = time.monotonic() + 20
                while time.monotonic() < deadline:
                    try:
                        if windows_birth(child_identity[0]) != child_identity[1]:
                            break
                    except OSError as error:
                        if getattr(error, "winerror", None) == 87:
                            break
                        raise
                    time.sleep(0.1)
                else:
                    raise RuntimeError("owned mysqld child did not stop")
            if process is not None and process.poll() is None:
                raise RuntimeError("owned mysqld did not stop")
            if args.artifacts and log.exists():
                args.artifacts.mkdir(parents=True, exist_ok=True)
                shutil.copy2(log, args.artifacts / "mysql-server.log")


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except EnvironmentBlocked as error:
        print("mysql environment blocked:", error, file=sys.stderr, flush=True)
        raise SystemExit(2)
    except (OSError, ValueError, subprocess.SubprocessError, RuntimeError) as error:
        print("mysql regression failed:", error, file=sys.stderr, flush=True)
        raise SystemExit(1)
