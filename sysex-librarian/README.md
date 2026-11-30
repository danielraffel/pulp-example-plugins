# Pulp SysEx Librarian

Build this standalone command-line tool with the Pulp v1.258.0 SDK. The
inspector, one-message capture, and filesystem publication code came from the
Pulp v1.258.0 SDK example. See [source provenance](https://github.com/Generous-Corp/pulp/tree/71ff719bf112d9dd7e8e377048761ff99cd0b454/examples/sysex-dump-inspector)
and the accompanying [MIT license](LICENSE-Pulp).

```sh
cmake -S sysex-librarian -B build/sysex-librarian -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/pulp-sdk
cmake --build build/sysex-librarian
ctest --test-dir build/sysex-librarian --output-on-failure
cmake --install build/sysex-librarian --prefix /path/to/librarian-install
```

## Capture a known number of messages

```sh
pulp-sysex-inspect --capture-batch "$input_id" backup.syx 8 30000
```

Select the MIDI input explicitly and supply the expected message count from
the device's dump procedure. Capture stops after that many complete frames
from the selected source and writes them in receive order. A partial batch,
malformed callback, timeout, disconnect, observed delivery loss, or Ctrl-C
before publication leaves the output unpublished. Existing destinations are
preserved. The capture validates transport framing. Device-specific backup
completeness still needs a profile that can check the expected message types,
addresses, and checksums.

## Keep a capture archive

```sh
mkdir -m 700 captures
pulp-sysex-inspect --archive-import backup.syx captures microkorg-edit-01.syx
pulp-sysex-inspect --archive-list captures
pulp-sysex-inspect captures/microkorg-edit-01.syx
```

Use a private existing directory. Capture can also write directly to that
directory. Import validates the entire file and preserves its original bytes.
Each archive entry is an ordinary `.syx` file with a plain ASCII name.
Listing reports names and byte sizes in order and skips symlinks,
subdirectories, and non-entry names. It scans at most 4,096 directory entries.
Use inspection or comparison to check the contents of an entry.

## Inspect a raw SysEx dump

Use this installed SDK example to identify the messages in a backup or check a
dump before importing it into a synth librarian. The inspector reports the
first bad byte or an incomplete frame at the end of the file. An oversized
file reports the first byte beyond the file limit before framing is checked. It does not open
a MIDI endpoint or write to the input file.

```sh
cmake -S sysex-librarian -B build/sysex-inspector -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/pulp-sdk
cmake --build build/sysex-inspector
build/sysex-inspector/pulp-sysex-inspect backup.syx
ctest --test-dir build/sysex-inspector --output-on-failure
```

The report is tab-separated and lists the one-based frame number, zero-based
file offset, framed length, payload length, and raw SysEx ID in hex. An ID of
`-` means no complete ID was present. Universal IDs such as `7E` are shown
as bytes. Device-specific checksums and patch contents are outside the framing
contract.

A strict dump contains consecutive complete `F0 ... F7` frames with 7-bit
payload bytes. The example accepts up to 16 MiB per file, 1 MiB per frame and
65,536 frames. An empty or invalid dump exits 1 with a diagnostic on standard
error and no frame report. A usage error exits 2. Successful inspection exits
0. Prefix a file named `--compare`, `--extract`, or `--capture` with `./` to
inspect it. Tests use Python 3.7 or newer. Configure with `-DBUILD_TESTING=OFF` to
build just the inspector.

Apps can call `pulp::midi::SysexDumpView::parse` on bytes they already own.
A successful view visits complete frame spans in file order and preserves
exact bytes. Keep the original bytes alive and unchanged while using the view.

## Verify an original microKORG dump

```sh
pulp-sysex-inspect --microkorg-verify edit captures/microkorg-edit-01.syx
pulp-sysex-inspect --microkorg-verify bank captures/microkorg-bank-01.syx
```

This checks the original 2002 Korg microKORG's manufacturer, model, dump
type, length, and packing. The edit-buffer dump is 297 bytes. The
internal-memory dump is 37,163 bytes and contains all 128 programs.
Korg also defines an all-data dump carrying global settings, which this
validator rejects. A program bank therefore describes a different destination
from the edit buffer. The validation command reads the file offline.
See Korg's MIDI implementation for functions 0x40 and 0x4C and packing
notes 1, 2, and 5.
[Korg MIDI implementation](https://www.korg.com/us/support/download/manual/0/104/2700/)

## Back up and restore an original microKORG

Use the original 2002 microKORG over a wired macOS CoreMIDI input and output.
Find the two IDs with `pulp-sysex-inspect --list-midi-ports`, enable SysEx on the device,
and use its global MIDI channel. Use a dedicated connection with no other
SysEx sender and let any previous dump finish before starting. The microKORG
protocol has no transaction IDs. Reply matching assumes a single request in
flight between the selected ports.

```sh
pulp-sysex-inspect --microkorg-backup edit "$input_id" "$output_id" 1 captures/edit.syx
pulp-sysex-inspect --microkorg-backup bank "$input_id" "$output_id" 1 captures/bank.syx
pulp-sysex-inspect --microkorg-restore edit "$input_id" "$output_id" 1 captures/edit.syx --confirm-edit-buffer
pulp-sysex-inspect --microkorg-restore bank "$input_id" "$output_id" 1 captures/bank.syx --confirm-program-bank
```

Edit restore replaces the current edit buffer. Bank restore replaces all 128
stored programs. Save a backup of the receiving device before bank restore.
The source dump's channel is rewritten to the explicitly selected channel.
Program-write, global-data, and all-data messages fall outside these commands.

Restore first requests the selected dump type from the device to check the
route. If the bytes already match, the command reports that result and skips
the write. Otherwise it sends the validated dump, waits for a data-load
acknowledgement, and requests the dump again. A repeated preflight dump cannot
verify a changed load. Unexpected matching replies detected between commands
abort the session. Backend queue admission, device acknowledgement,
and byte-for-byte readback have separate results. Failed readback leaves the
load unverified. The tool sends one command at a time with at least 100 ms
between a response and the next command. The optional timeout is per
exchange and defaults to 45 seconds to allow a full bank at MIDI wire speed.
Ctrl-C stops further commands and aborts local publication. Data already
queued to CoreMIDI may still reach the device.

The automated fixtures cover both payload-only and wire-framed replies. The
macOS suite also completes both round trips through native virtual CoreMIDI
endpoints using the installed SDK. Physical microKORG interoperability still
needs qualification.

## Save one message from a MIDI input

```sh
build/sysex-inspector/pulp-sysex-inspect --capture <input-port-id> backup.syx 30000
```

Select an exact online input ID as listed by the SDK's MIDI input enumeration.
The inspector takes the first SysEx delivery from this source and ignores later
callbacks. CoreMIDI delivers a SysEx7 payload, so the inspector adds `F0` and
`F7`. Linux ALSA delivers the wire frame with those bytes already present.
The command is unavailable on Windows.

The inspector validates exactly one complete frame before writing it and uses
the same owner-only directory and no-replace publication as extraction.
The wait starts once the input opens. The timeout defaults to 30 seconds and
accepts 1 to 3,600,000 milliseconds. A timeout, a disconnect detected before
delivery, an oversized or malformed delivery, or an existing destination
produces an error.

This scope starts at the backend callback. On CoreMIDI, the SDK's SysEx7
reassembler has a 64 KiB payload limit, so larger transfers can be discarded
before this command sees them. Transport reassembly can also discard partial,
oversized, or otherwise unsupported messages before delivery. The
inspector can detect a disconnect only when the backend reports that its input
has closed. A saved frame does not establish that preceding messages or a
device-specific bank arrived. A bank backup requires the device protocol's
own completion criterion.

## Compare and extract frames

```sh
build/sysex-inspector/pulp-sysex-inspect --compare before.syx after.syx
build/sysex-inspector/pulp-sysex-inspect --extract backup.syx 2 selected.syx
```

Comparison validates both dumps before reporting. It compares corresponding
frames byte for byte in file order and prints changed or unmatched frames as
tab-separated rows. Offsets are zero-based within each file. The first
differing byte is zero-based within the framed message. Identical dumps exit
0 with only the header. Valid dumps with differences exit 3. Read or
validation failures exit 1 with no comparison report and identify the left
or right input.

Extraction takes a one-based frame number and writes its original bytes,
including F0 and F7, to a new file after validating the whole dump. It writes
to an owner-only staging file and publishes the complete frame with a hard
link. An existing destination is never overwritten. Choose a readable
directory you own with write access restricted to your account by its
permissions and ACL.
On macOS, extraction stages next to the destination on local APFS with
ownership enabled and rejects file-inheritable ACL grants. On Linux, extraction
uses an anonymous file on ext, XFS, Btrfs or tmpfs with `O_TMPFILE` support and
publishes through `/proc/self/fd`. Choose a destination on a supported
filesystem when working with dumps on other mounts. Inspect and compare remain
available on Windows.

Successful extraction exits 0. A malformed frame-number argument or missing
argument exits 2. A valid frame number outside the dump, a failed write, or
a destination conflict exits 1. On macOS, if publication succeeds but staging
cleanup fails, extraction exits 4 and identifies the leftover staging file
on standard error. An unpublished extraction with a cleanup failure also
reports the leftover file and exits 1.

Set `PULP_SYSEX_TEST_DIR` to a writable directory on a supported filesystem
to choose where CTest stages its extraction fixtures.

On macOS, pass either of these optional directories to exercise volume refusal.
Set `PULP_SYSEX_TEST_NOOWNERS_DIR` to a writable directory on a volume with
ownership disabled, or `PULP_SYSEX_TEST_HFS_DIR` to one on an HFS+ volume with
ownership enabled.

On Linux, set `PULP_SYSEX_TEST_REMOTE_DIR` to a writable directory on an
unsupported mount to test refusal there. Set `PULP_SYSEX_TEST_STRACE` to a
`strace` executable with fault injection support to check writeback failures
before publication.
