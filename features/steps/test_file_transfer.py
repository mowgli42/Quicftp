"""pytest-bdd steps for features/file-transfer.feature (CI-bound scenarios only)."""
from __future__ import annotations

import os
import subprocess
from pathlib import Path

import pytest
from pytest_bdd import given, parsers, scenario, then, when

REPO_ROOT = Path(__file__).resolve().parents[2]
_TEST_PORT = os.environ.get("QUICFTP_TEST_PORT", "8443")
_TEST_REMOTE = f"localhost:{_TEST_PORT}"


@scenario("../file-transfer.feature", "Single file upload")
def test_single_file_upload() -> None:
    """Primary upload flow against live Caddy WebDAV over HTTP/3."""


@pytest.fixture(autouse=True)
def _workdir(bdd_context: dict, tmp_path: Path) -> None:
    bdd_context.setdefault("workdir", tmp_path)


@given(parsers.parse("the quicftp client is built at build/quicftpclient"))
def client_is_built(bdd_context: dict) -> None:
    client = REPO_ROOT / "build" / "quicftpclient"
    assert client.is_file(), f"Build the client first; missing {client}"
    bdd_context["client"] = client


@given(
    parsers.parse(
        "a Caddy WebDAV server is running on localhost:443 over HTTP/3"
    )
)
def caddy_server_running(bdd_context: dict, docker_server: str) -> None:
    bdd_context["server_name"] = docker_server


@given(parsers.parse('a local file "{name}" with content "{content}"'))
def local_file_with_content(
    bdd_context: dict, name: str, content: str
) -> None:
    work: Path = bdd_context["workdir"]
    (work / name).write_text(content, encoding="utf-8")


@when(parsers.parse('I run "{command}"'))
def run_cli_command(bdd_context: dict, command: str) -> None:
    client: Path = bdd_context["client"]
    work: Path = bdd_context["workdir"]
    command = command.replace("localhost:443", _TEST_REMOTE)
    parts = command.split()
    if parts and parts[0] == "quicftpclient":
        parts[0] = str(client)
    result = subprocess.run(
        parts,
        cwd=work,
        capture_output=True,
        text=True,
        check=False,
    )
    bdd_context["output"] = result.stdout + result.stderr
    bdd_context["returncode"] = result.returncode


@then(parsers.parse('the output contains "{text}"'))
def output_contains(bdd_context: dict, text: str) -> None:
    out = bdd_context.get("output", "")
    assert text in out, f"expected {text!r} in:\n{out}"


@then(parsers.parse('the server stores the file at "{remote_path}"'))
def server_stores_file(bdd_context: dict, remote_path: str) -> None:
    name = remote_path.rstrip("/").split("/")[-1]
    server = bdd_context["server_name"]
    result = subprocess.run(
        ["docker", "exec", server, "cat", f"/data/files/{name}"],
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0, result.stderr
    assert result.stdout.strip(), f"empty object for {remote_path}"