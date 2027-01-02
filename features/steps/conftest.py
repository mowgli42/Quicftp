"""Shared fixtures for Gherkin functional scenarios (Caddy + built CLI)."""
from __future__ import annotations

import subprocess
import time
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
SERVER_NAME = "quicftp-functional-server"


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
            "443:443/udp",
            "-p",
            "443:443/tcp",
            "-p",
            "80:80",
            "--name",
            SERVER_NAME,
            "quicftp-caddy",
        ],
        check=True,
    )
    for _ in range(15):
        probe = subprocess.run(
            ["curl", "-sk", "https://localhost:443/"],
            capture_output=True,
        )
        if probe.returncode == 0:
            break
        time.sleep(2)
    else:
        pytest.fail("Caddy server did not become ready on https://localhost:443/")
    yield SERVER_NAME
    subprocess.run(["docker", "rm", "-f", SERVER_NAME], capture_output=True)


@pytest.fixture
def bdd_context() -> dict:
    return {}