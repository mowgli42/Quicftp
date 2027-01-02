"""Shared fixtures for Gherkin functional scenarios (Caddy + built CLI)."""
from __future__ import annotations

import os
import subprocess
import time
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
SERVER_NAME = "quicftp-functional-server"
TEST_PORT = os.environ.get("QUICFTP_TEST_PORT", "8443")
TEST_REMOTE = f"localhost:{TEST_PORT}"


@pytest.fixture(scope="module")
def docker_server() -> str:
    subprocess.run(["docker", "rm", "-f", SERVER_NAME], capture_output=True)
    subprocess.run(
        ["docker", "build", "-t", "quicftp-caddy", "./docker/caddy"],
        check=True,
        cwd=REPO_ROOT,
    )
    subprocess.run(
        [
            "docker",
            "run",
            "-d",
            "-p",
            f"{TEST_PORT}:443/udp",
            "-p",
            f"{TEST_PORT}:443/tcp",
            "--name",
            SERVER_NAME,
            "quicftp-caddy",
        ],
        check=True,
    )
    for _ in range(15):
        probe = subprocess.run(
            ["curl", "-sk", f"https://{TEST_REMOTE}/"],
            capture_output=True,
        )
        if probe.returncode == 0:
            break
        time.sleep(2)
    else:
        pytest.fail(f"Caddy server did not become ready on https://{TEST_REMOTE}/")
    yield SERVER_NAME
    subprocess.run(["docker", "rm", "-f", SERVER_NAME], capture_output=True)


@pytest.fixture
def bdd_context() -> dict:
    return {}