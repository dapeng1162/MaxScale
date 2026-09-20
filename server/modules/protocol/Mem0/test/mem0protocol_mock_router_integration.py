#!/usr/bin/env python3

import http.client
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys
import time
from pathlib import Path


INSTALL = Path(os.environ.get("MAXSCALE_INSTALL", "/workspaces/run/mxs"))
RUN = Path("/workspaces/run/mem0protocol-mock")
CONFIG = RUN / "conf" / "mem0protocol-mock.cnf"
PLAIN_CONFIG = RUN / "conf" / "mem0protocol-plain-rejected.cnf"
TLS_DIR = RUN / "conf" / "tls"
TLS_CERT = TLS_DIR / "mem0protocol-cert.pem"
TLS_KEY = TLS_DIR / "mem0protocol-key.pem"
MAXSCALE = INSTALL / "bin" / "maxscale"
MAXCTRL = INSTALL / "bin" / "maxctrl"
LIBDIR = os.environ.get("MAXSCALE_MODULE_DIR")
WORKER_PYTHON = Path(
    os.environ.get("MEM0WRAP_WORKER_PYTHON", "/usr/local/python3.11/bin/python3.11")
)
if not WORKER_PYTHON.exists():
    WORKER_PYTHON = Path(sys.executable)
HTTP_PORT = 18080
ADMIN_PORT = 18989
HASH_A = "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-ab12cd34ef56gh78"
HASH_B = "hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-cd34ef56gh78ij90"
HASH_C = "hmac-sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc-ef56gh78ij90kl12"
SHARD_DB_1 = "mem0_shard1"
SHARD_DB_2 = "mem0_shard2"
DB_A = "user_ab12cd34ef56gh78"
DB_B = "user_cd34ef56gh78ij90"
DB_C = "user_ef56gh78ij90kl12"


def resolve_module_dir():
    if LIBDIR:
        return Path(LIBDIR)

    for candidate in (INSTALL / "lib", INSTALL / "lib64" / "maxscale"):
        if (candidate / "libmem0protocol.so").exists() and (candidate / "libmem0wrap.so").exists():
            return candidate

    return INSTALL / "lib"


def require_installed():
    module_dir = resolve_module_dir()
    required = [
        MAXSCALE,
        MAXCTRL,
        module_dir / "libmem0protocol.so",
        module_dir / "libmem0wrap.so",
    ]
    missing = [str(path) for path in required if not path.exists()]
    if missing:
        raise RuntimeError("missing installed files: " + ", ".join(missing))


def prepare_runtime():
    shutil.rmtree(RUN, ignore_errors=True)
    for path in ["cache", "conf", "conf/maxscale.cnf.d", "conf/tls", "log", "share/maxscale",
                 "var/run/maxscale"]:
        (RUN / path).mkdir(parents=True, exist_ok=True)

    subprocess.run(
        [
            "openssl",
            "req",
            "-x509",
            "-newkey",
            "rsa:2048",
            "-sha256",
            "-days",
            "1",
            "-nodes",
            "-keyout",
            str(TLS_KEY),
            "-out",
            str(TLS_CERT),
            "-subj",
            "/CN=localhost",
            "-addext",
            "subjectAltName=DNS:localhost,IP:127.0.0.1",
        ],
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )

    module_dir = resolve_module_dir()
    CONFIG.write_text(
        f"""
[maxscale]
cachedir={RUN}/cache
datadir={RUN}/cache
language={INSTALL}/share/maxscale
libdir={module_dir}
load_persisted_configs=true
logdir={RUN}/log
module_configdir={RUN}/conf
persist_runtime_changes=true
persistdir={RUN}/conf/maxscale.cnf.d
piddir={RUN}/var/run/maxscale
threads=1
admin_port={ADMIN_PORT}
admin_auth=false

[server1]
type=server
address=127.0.0.1
port=3001

[server2]
type=server
address=127.0.0.1
port=3002

[server3]
type=server
address=127.0.0.1
port=3003

[server4]
type=server
address=127.0.0.1
port=3004

[shard1]
type=include
servers=server1,server2
database={SHARD_DB_1}
key_hashes={HASH_A},{HASH_B}

[shard2]
type=include
servers=server3,server4
database={SHARD_DB_2}
key_hashes={HASH_C}

[Mem0wrap-Service]
type=service
router=mem0wrap
topology=shard1,shard2
user=mem0_mock
password=mem0_mock
worker_python={WORKER_PYTHON}

[Mem0wrap-Empty-Service]
type=service
router=mem0wrap
user=mem0_mock
password=mem0_mock
worker_python={WORKER_PYTHON}

[Mem0-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port={HTTP_PORT}
ssl=true
ssl_key={TLS_KEY}
ssl_cert={TLS_CERT}
ssl_version=TLSv1.2,TLSv1.3
mem0protocol.max_body_size=1Mi
mem0protocol.max_header_size=16Ki
mem0protocol.api_key_hash_max_length=128
""".lstrip(),
        encoding="utf-8",
    )

    PLAIN_CONFIG.write_text(
        f"""
[maxscale]
cachedir={RUN}/cache
datadir={RUN}/cache
language={INSTALL}/share/maxscale
libdir={module_dir}
load_persisted_configs=false
logdir={RUN}/log
module_configdir={RUN}/conf
persist_runtime_changes=false
persistdir={RUN}/conf/maxscale.cnf.d
piddir={RUN}/var/run/maxscale
threads=1
admin_port={ADMIN_PORT}
admin_auth=false

[Mem0wrap-Service]
type=service
router=mem0wrap
user=mem0_mock
password=mem0_mock
worker_python={WORKER_PYTHON}

[Mem0-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port={HTTP_PORT}
mem0protocol.max_body_size=1Mi
mem0protocol.max_header_size=16Ki
mem0protocol.api_key_hash_max_length=128
""".lstrip(),
        encoding="utf-8",
    )


def tls_context():
    context = ssl.create_default_context()
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    return context


def tls_connection():
    raw = socket.create_connection(("127.0.0.1", HTTP_PORT), timeout=5)
    return tls_context().wrap_socket(raw, server_hostname="localhost")


def wait_for_port(port, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return
        except OSError:
            time.sleep(0.1)
    raise RuntimeError(f"port {port} did not open")


def start_maxscale():
    output = RUN / "log" / "mem0protocol-mock.output"
    env = os.environ.copy()
    env["MEM0WRAP_WORKER_MOCK"] = "1"
    proc = subprocess.Popen(
        [str(MAXSCALE), "--nodaemon", "--user=root", f"--config={CONFIG}"],
        stdout=output.open("ab"),
        stderr=subprocess.STDOUT,
        env=env,
    )
    try:
        wait_for_port(ADMIN_PORT)
        wait_for_port(HTTP_PORT)
        set_initial_server_states()
        return proc
    except Exception:
        proc.terminate()
        proc.wait(timeout=5)
        raise


def assert_plain_listener_rejected():
    proc = subprocess.run(
        [str(MAXSCALE), "--config-check", "--user=root", f"--config={PLAIN_CONFIG}"],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=10,
    )
    assert_true(proc.returncode != 0, "plain mem0protocol listener config-check succeeded")
    assert_true("requires HTTPS" in proc.stdout, proc.stdout)


def admin_request(method, path, body=None):
    conn = http.client.HTTPConnection("127.0.0.1", ADMIN_PORT, timeout=5)
    payload = None
    headers = {}
    if body is not None:
        payload = json.dumps(body, separators=(",", ":"))
        headers["Content-Type"] = "application/json"

    conn.request(method, path, body=payload, headers=headers)
    response = conn.getresponse()
    data = response.read().decode("utf-8")
    conn.close()
    return response.status, data


def set_state(server, state):
    status, body = admin_request("PUT", f"/v1/servers/{server}/set?state={state}")
    assert_true(status == 204, f"set {server} {state} returned {status}: {body}")


def clear_state(server, state):
    status, body = admin_request("PUT", f"/v1/servers/{server}/clear?state={state}")
    assert_true(status == 204, f"clear {server} {state} returned {status}: {body}")


def set_initial_server_states():
    set_state("server1", "running")
    set_state("server1", "master")
    set_state("server3", "running")
    set_state("server3", "master")


def request(method, path, body=None, api_key=HASH_A):
    conn = http.client.HTTPSConnection("127.0.0.1", HTTP_PORT, timeout=5, context=tls_context())
    headers = {"Authorization": f"Token {api_key}"}
    if body is not None:
        headers["Content-Type"] = "application/json"
        body = json.dumps(body, separators=(",", ":"))
    conn.request(method, path, body=body, headers=headers)
    response = conn.getresponse()
    payload = response.read().decode("utf-8")
    conn.close()
    return response.status, dict(response.getheaders()), payload


def read_response(sock):
    data = b""
    response, _ = read_response_from_buffer(sock, data)
    return response


def read_response_from_buffer(sock, data):
    while b"\r\n\r\n" not in data:
        chunk = sock.recv(4096)
        if not chunk:
            raise RuntimeError("connection closed before headers")
        data += chunk

    header, rest = data.split(b"\r\n\r\n", 1)
    lines = header.decode("iso-8859-1").split("\r\n")
    status = int(lines[0].split(" ")[1])
    headers = {}
    for line in lines[1:]:
        key, value = line.split(":", 1)
        headers[key.lower()] = value.strip()

    length = int(headers.get("content-length", "0"))
    while len(rest) < length:
        rest += sock.recv(length - len(rest))

    return (status, headers, rest[:length].decode("utf-8")), rest[length:]


def raw_keep_alive():
    with tls_connection() as sock:
        req = (
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            f"Authorization: Token {HASH_A}\r\n"
            "\r\n"
        ).encode("ascii")
        sock.sendall(req)
        first = read_response(sock)
        sock.sendall(req)
        second = read_response(sock)
        return first, second


def raw_changed_key():
    with tls_connection() as sock:
        first = (
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            f"Authorization: Token {HASH_A}\r\n"
            "\r\n"
        )
        second = (
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            f"Authorization: Token {HASH_B}\r\n"
            "\r\n"
        )
        sock.sendall(first.encode("ascii"))
        ok = read_response(sock)
        sock.sendall(second.encode("ascii"))
        rejected = read_response(sock)
        return ok, rejected


def raw_pipelining():
    with tls_connection() as sock:
        req = (
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            f"Authorization: Token {HASH_A}\r\n"
            "\r\n"
        ).encode("ascii")
        sock.sendall(req + req)
        first, buffered = read_response_from_buffer(sock, b"")
        second, _ = read_response_from_buffer(sock, buffered)
        return first, second


def raw_plain_http_rejected():
    try:
        with socket.create_connection(("127.0.0.1", HTTP_PORT), timeout=5) as sock:
            sock.settimeout(1)
            sock.sendall(
                b"GET /v1/ping/ HTTP/1.1\r\n"
                b"Host: localhost\r\n"
                + f"Authorization: Token {HASH_A}\r\n".encode("ascii") +
                b"\r\n"
            )
            data = sock.recv(16)
            return data == b""
    except (ConnectionResetError, OSError, socket.timeout):
        return True


def assert_true(value, message):
    if not value:
        raise AssertionError(message)


def route_from_body(body):
    return json.loads(body)["route"]


def error_request_id(status, body):
    payload = json.loads(body)
    request_id = payload.get("request_id")
    assert_true(isinstance(request_id, int) and request_id > 0,
                f"error status {status} missing request_id: {body}")
    return request_id


def assert_logged_error(request_id, status):
    log = RUN / "log" / "maxscale.log"
    deadline = time.monotonic() + 5
    needle_id = f"request_id={request_id}"
    needle_status = f"status={status}"

    while time.monotonic() < deadline:
        text = log.read_text(encoding="utf-8") if log.exists() else ""
        for line in text.splitlines():
            if needle_id in line and needle_status in line:
                return
        time.sleep(0.1)

    tail = log.read_text(encoding="utf-8")[-2000:] if log.exists() else "<missing log>"
    raise AssertionError(f"missing log line with {needle_id} and {needle_status}: {tail}")


def expect_route(api_key, shard_id, server, shard_database, tenant_schema):
    status, _, body = request("GET", "/v1/ping/", api_key=api_key)
    assert_true(status == 200, f"route status {status}: {body}")
    route = route_from_body(body)
    assert_true(route["shard_id"] == shard_id, body)
    assert_true(route["server"] == server, body)
    assert_true(route["shard_database"] == shard_database, body)
    assert_true(route["tenant_schema"] == tenant_schema, body)
    return route


def topology_json(generation, shard1_hashes, shard2_hashes, shard1_servers=None, shard2_servers=None):
    shard1_servers = shard1_servers or ["server1", "server2"]
    shard2_servers = shard2_servers or ["server3", "server4"]

    return {
        "schema_version": 1,
        "generation": generation,
        "shards": {
            "shard1": {
                "database": SHARD_DB_1,
                "servers": {
                    server: {}
                    for server in shard1_servers
                },
                "key_hashes": shard1_hashes,
            },
            "shard2": {
                "database": SHARD_DB_2,
                "servers": {
                    server: {}
                    for server in shard2_servers
                },
                "key_hashes": shard2_hashes,
            },
        },
    }


def patch_topology(topology):
    return admin_request(
        "PATCH",
        "/v1/services/Mem0wrap-Service",
        {
            "data": {
                "id": "Mem0wrap-Service",
                "type": "services",
                "attributes": {
                    "parameters": {
                        "topology": topology,
                    },
                },
            },
        },
    )


def get_service_topology():
    status, body = admin_request("GET", "/v1/services/Mem0wrap-Service")
    assert_true(status == 200, f"service GET returned {status}: {body}")
    return json.loads(body)["data"]["attributes"]["parameters"]["topology"]


def get_mem0wrap_topology(service="Mem0wrap-Service"):
    status, body = admin_request("GET", f"/v1/maxscale/modules/mem0wrap/topology?{service}")
    assert_true(status == 200, f"topology GET for {service} returned {status}: {body}")
    return json.loads(body)["meta"]


def find_topology_shard(meta, shard_id):
    for shard in meta["shards"]:
        if shard["id"] == shard_id:
            return shard
    raise AssertionError(f"missing shard {shard_id}: {meta}")


def assert_route_mapping(shard, api_key_hash, tenant_schema):
    for route in shard["routes"]:
        if route["api_key_hash"] == api_key_hash:
            assert_true(route["tenant_schema"] == tenant_schema, str(route))
            assert_true(route["tenant_role"] == "mem0_tenant_" + tenant_schema.removeprefix("user_"),
                        str(route))
            assert_true("api_key" not in route, str(route))
            return
    raise AssertionError(f"missing route {api_key_hash}: {shard}")


def assert_topology_meta(meta, generation, shard_id, database, current_master, api_key_hash, tenant_schema):
    assert_true(meta["configured"] is True, str(meta))
    assert_true(meta["schema_version"] == 1, str(meta))
    assert_true(meta["generation"] == generation, str(meta))

    shard = find_topology_shard(meta, shard_id)
    assert_true(shard["database"] == database, str(shard))
    assert_true(shard["routing_status"] == "ok", str(shard))
    assert_true(shard["current_master"] == current_master, str(shard))
    assert_true(any(server["name"] == current_master and server["current_master"] for server in shard["servers"]),
                str(shard))
    assert_route_mapping(shard, api_key_hash, tenant_schema)


def assert_empty_topology_meta():
    meta = get_mem0wrap_topology("Mem0wrap-Empty-Service")
    assert_true(meta["configured"] is False, str(meta))
    assert_true(meta["schema_version"] == 1, str(meta))
    assert_true(meta["generation"] == 0, str(meta))
    assert_true(meta["shards"] == [], str(meta))


def assert_missing_topology_service_not_found():
    status, body = admin_request("GET", "/v1/maxscale/modules/mem0wrap/topology?No-Such-Service")
    assert_true(status == 400, f"missing service topology returned {status}: {body}")
    assert_true("service not found" in body, body)


def assert_maxctrl_topology_contains(*needles):
    proc = subprocess.run(
        [
            str(MAXCTRL),
            "--hosts",
            f"127.0.0.1:{ADMIN_PORT}",
            "--user",
            "admin",
            "--password",
            "mariadb",
            "show",
            "service",
            "Mem0wrap-Service",
            "topology",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=15,
    )
    assert_true(proc.returncode == 0, proc.stdout)
    for needle in needles:
        assert_true(needle in proc.stdout, proc.stdout)


def run_checks():
    status, _, body = request("GET", "/v1/ping/")
    assert_true(status == 200, f"ping status {status}: {body}")
    payload = json.loads(body)
    assert_true(payload["router"] == "mem0wrap", body)
    assert_true(payload["mode"] == "worker_mock", body)
    assert_true(payload["request"]["path"] == "/v1/ping/", body)
    assert_true(payload["route"]["shard_id"] == "shard1", body)
    assert_true(payload["route"]["server"] == "server1", body)
    assert_true(payload["route"]["shard_database"] == SHARD_DB_1, body)
    assert_true(payload["route"]["tenant_schema"] == DB_A, body)
    assert_true(HASH_A not in body and "Authorization" not in body, body)

    status, _, body = request("POST", "/v1/memories/?user_id=u1", {"messages": []})
    assert_true(status == 200, f"post status {status}: {body}")
    payload = json.loads(body)
    assert_true(payload["request"]["method"] == "POST", body)
    assert_true(payload["request"]["body"] == '{"messages":[]}', body)

    status, _, body = request("GET", "/v1/ping/", api_key="")
    assert_true(status == 401, f"empty api key returned {status}")
    request_id = error_request_id(status, body)
    assert_logged_error(request_id, status)

    first, second = raw_keep_alive()
    assert_true(first[0] == 200 and second[0] == 200, f"keep-alive failed: {first}, {second}")

    ok, rejected = raw_changed_key()
    assert_true(ok[0] == 200, f"first changed-key request failed: {ok}")
    assert_true(rejected[0] == 401, f"changed key returned {rejected}")
    request_id = error_request_id(rejected[0], rejected[2])
    assert_true(request_id == 2, f"changed-key request id should be 2: {rejected[2]}")
    assert_logged_error(request_id, rejected[0])

    first, second = raw_pipelining()
    assert_true(first[0] == 200 and second[0] == 200, f"pipelining failed: {first}, {second}")

    assert_true(raw_plain_http_rejected(), "plain HTTP request was accepted by HTTPS listener")

    expect_route(HASH_A, "shard1", "server1", SHARD_DB_1, DB_A)
    expect_route(HASH_C, "shard2", "server3", SHARD_DB_2, DB_C)
    assert_topology_meta(get_mem0wrap_topology(), 0, "shard1", SHARD_DB_1, "server1", HASH_A, DB_A)
    assert_empty_topology_meta()
    assert_missing_topology_service_not_found()
    assert_maxctrl_topology_contains("shard1", SHARD_DB_1, DB_A, "server1")

    clear_state("server1", "master")
    set_state("server2", "running")
    set_state("server2", "master")
    expect_route(HASH_A, "shard1", "server2", SHARD_DB_1, DB_A)

    clear_state("server2", "running")
    status, _, body = request("GET", "/v1/ping/", api_key=HASH_A)
    assert_true(status == 503, f"non-running master returned {status}: {body}")
    request_id = error_request_id(status, body)
    assert_logged_error(request_id, status)

    set_state("server1", "master")
    expect_route(HASH_A, "shard1", "server1", SHARD_DB_1, DB_A)

    status, body = patch_topology(topology_json(
        2,
        [HASH_B],
        [HASH_A, HASH_C],
    ))
    assert_true(status == 204, f"valid topology PATCH returned {status}: {body}")
    route = expect_route(HASH_A, "shard2", "server3", SHARD_DB_2, DB_A)
    assert_true(route["generation"] == 2, str(route))

    service_topology = get_service_topology()
    assert_true(service_topology["generation"] == 2, str(service_topology))
    assert_topology_meta(get_mem0wrap_topology(), 2, "shard2", SHARD_DB_2, "server3", HASH_A, DB_A)
    assert_maxctrl_topology_contains("shard2", SHARD_DB_2, DB_A, "server3")

    status, body = patch_topology(topology_json(
        3,
        [HASH_A],
        [HASH_C],
        shard1_servers=["missing-server"],
    ))
    assert_true(status == 400, f"invalid topology PATCH returned {status}: {body}")
    expect_route(HASH_A, "shard2", "server3", SHARD_DB_2, DB_A)

    persisted = RUN / "conf" / "maxscale.cnf.d" / "Mem0wrap-Service.cnf"
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline and not persisted.exists():
        time.sleep(0.1)
    assert_true(persisted.exists(), "runtime service config was not persisted")
    persisted_text = persisted.read_text(encoding="utf-8")
    assert_true("topology={\"schema_version\":1,\"generation\":2," in persisted_text, persisted_text)
    assert_true("\"database\":\"" + SHARD_DB_2 + "\"" in persisted_text, persisted_text)
    assert_true("\"key_hashes\":[\"" + HASH_A + "\",\"" + HASH_C + "\"]" in persisted_text, persisted_text)
    assert_true("api_key_hashes" not in persisted_text, persisted_text)


def main():
    require_installed()
    prepare_runtime()
    assert_plain_listener_rejected()
    proc = start_maxscale()
    try:
        run_checks()
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)

    proc = start_maxscale()
    try:
        expect_route(HASH_A, "shard2", "server3", SHARD_DB_2, DB_A)
        assert_topology_meta(get_mem0wrap_topology(), 2, "shard2", SHARD_DB_2, "server3", HASH_A, DB_A)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"mem0protocol integration failed: {exc}", file=sys.stderr)
        sys.exit(1)
