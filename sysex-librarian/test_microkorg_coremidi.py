"""Exercise the installed SDK transport via native virtual CoreMIDI endpoints."""

from pathlib import Path
import os
import select
import subprocess
import sys
import tempfile


def invoke(binary, *args):
    result = subprocess.run([binary, *map(str, args)], text=True, capture_output=True, timeout=75)
    if result.returncode:
        raise AssertionError((result.args, result.returncode, result.stdout, result.stderr))
    return result


def test_transfer(binary, fixture, directory):
    with subprocess.Popen([fixture], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True) as peer:
        try:
            if not select.select([peer.stdout], [], [], 5)[0]:
                raise AssertionError("virtual CoreMIDI peer did not publish its endpoint IDs")
            source, destination = peer.stdout.readline().split()
            ports = invoke(binary, "--list-midi-ports").stdout.splitlines()
            assert any(row.startswith(f"input\t{source}\tonline\t") for row in ports), ports
            assert any(row.startswith(f"output\t{destination}\tonline\t") for row in ports), ports
            for kind, function, payload_size, confirm in (
                ("edit", 0x40, 291, "--confirm-edit-buffer"),
                ("bank", 0x4C, 37157, "--confirm-program-bank"),
            ):
                backup = directory / f"{kind}-backup.syx"
                output = directory / f"{kind}-readback.syx"
                args = (kind, source, destination, 5)
                invoke(binary, "--microkorg-backup", *args, backup)
                expected = bytearray([0xF0, 0x42, 0x34, 0x58, function, 0, 0x11])
                expected += bytes(payload_size - 2) + bytes([0xF7])
                assert backup.read_bytes() == expected, kind
                expected[6] = 0x23
                backup.write_bytes(expected)
                result = invoke(binary, "--microkorg-restore", *args, backup, confirm)
                assert result.stdout == "microKORG verified by readback\n", result
                assert "acknowledged the load" in result.stderr, result
                invoke(binary, "--microkorg-backup", *args, output)
                assert output.read_bytes() == expected, kind
                unchanged = invoke(binary, "--microkorg-restore", *args, backup, confirm)
                assert unchanged.stdout == "microKORG already matches; no restore sent\n", unchanged
                assert not unchanged.stderr, unchanged
            peer.stdin.write("quit\n")
            peer.stdin.flush()
            remaining, errors = peer.communicate(timeout=5)
            assert peer.returncode == 0 and remaining.strip() == "10 2", (remaining, errors)
        finally:
            if peer.poll() is None:
                peer.kill()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=os.environ.get("PULP_SYSEX_TEST_DIR") or None) as directory:
        test_transfer(sys.argv[1], sys.argv[2], Path(directory))
