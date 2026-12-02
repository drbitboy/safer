# INDI Store-and-Forward — Starter C++ Implementation

Corresponds to `indi-store-and-forward-design.md` decisions as of this session.

**noSQL branch**: the SQLite-backed, outbound-only `OutboundStore` has
been replaced with `FileMailbox` (`lib/mailbox.cpp` +
`include/mailbox.hpp`) — a file-backed, directionless store used on
**both** sides now. `spool.hpp/.cpp` (the old inbound-only file spool)
has been removed; `FileMailbox` supersedes it. `wire_format.hpp/.cpp`
gained a `msg_type` field (`"def"|"set"|"new"`) to support the
file-naming key, and `indi_xml_bridge.cpp`'s `recomposeVectorXml()`
now derives `def`/`set`/`new` from that field directly instead of a
separate bool.

## Directory layout

```
indi-saf-cpp/
  Makefile          builds saf_local and runs the test suite -- see below
  lib/              our own library .cpp files (no main())
  include/          our own .hpp/.h files
  app/              files WITH a main() -- currently just saf_local.cpp
  third_party/liblilxml/
                    vendored liblilxml/base64 source (see below)
../test/            test .cpp files (sibling directory, outside this
                    package)
```

`#include` lines throughout this package use plain quoted filenames
(e.g. `#include "mailbox.hpp"`), never relative paths like
`"../include/mailbox.hpp"` — the Makefile's `-Iinclude
-Ithird_party/liblilxml` flags are what make those resolve correctly
regardless of which subdirectory a `.cpp` file lives in. If you add a
new file, don't put path components in its `#include` lines; add an
`-I` flag to the Makefile instead if it's a genuinely new search root.

## Building

```
cd indi-saf-cpp
make            # builds ./saf_local
make test       # builds and runs all three test binaries in ../test/
make clean      # removes build/ and the saf_local binary
```

`make` and `make test` both actually succeed end-to-end now — this is
the first point in the project where `saf_local` has been a real,
linked, runnable binary (`./saf_local --help` works), since it's the
first point `liblilxml` has had real `.c` source available to link
against rather than just header declarations. All object files land
in `build/` (gitignored).

## What's implemented and self-contained (no unverified dependencies)

- `include/mailbox.hpp` + `lib/mailbox.cpp` — file-backed mailbox, one
  instance per direction (an outbound instance and a separate inbound
  instance). One `init.`→`ready.` file per `(msg_type, device,
  property, element)` key in that instance's directory; same-key
  writes overwrite the pending file in place for latest-value-wins,
  exactly mirroring what SQLite's `ON CONFLICT DO UPDATE` gave the
  earlier, outbound-only version. See the header for the full filename
  scheme and the confirmed design choice: `msg_type` IS part of the
  key (a pending `def` and a pending `set` for the same element are
  two separate files), and cross-key delivery order is not preserved
  or required — only same-key latest-value-wins matters.

  `peekPending()` uses a two-phase claim-then-glob scheme:
  `ready.*`→`sending.*` (atomic rename, claims ownership) then globs
  `sending.*` independently. This makes `erase()` race-free against a
  concurrent `upsert()` — `upsert()` never touches a `sending.*` file
  — and gives crash recovery for free with no reaper/timeout: a
  leftover `sending.*` from a reader that died mid-handling is either
  retried untouched (no newer `ready.*` arrived) or correctly
  superseded (a newer `ready.*` overwrote it, which is
  latest-value-wins doing its job, not data loss). See
  `../test/mailbox_smoketest.cpp` (`make test-mailbox`) for a runnable
  check of both cases, plus same-key overwrite and the
  msg_type-is-part-of-the-key behavior.
- `include/wire_format.hpp` + `lib/wire_format.cpp` — text wire
  format, isolated in its own function per your instruction, so it can
  be swapped for something more compact later without touching 3a,
  1b, or `FileMailbox`. Also doubles as the on-disk content of each
  `FileMailbox` pending file (both directions), and carries the
  `msg_type` field.
- `include/link_api.hpp` — stubbed `ILinkApi` interface with a trivial
  `StubLinkApi` for local dev/testing, per your instruction to stub
  the link API out. Outbound (3a) side only.
- `include/indiserver_api.hpp` — stubbed `IIndiServerApi` interface
  with a trivial `StubIndiServerApi`, mirroring `ILinkApi`'s pattern,
  for 1b's not-yet-implemented connection to the local `indiserver`.
  Not used by `saf_local.cpp` (see below) — kept as illustration of
  the separate-thread alternative `example_1b_loop.cpp` demonstrates.
- `lib/example_3a_loop.cpp` — illustrative outbound drain loop: drains
  the outbound `FileMailbox`, sends each record over `ILinkApi`,
  erases the file on accepted send.
- `lib/example_1b_loop.cpp` — illustrative inbound drain loop, the
  mirror of the above: drains the inbound `FileMailbox`, calls
  `recomposeVectorXml()`, sends the result to `IIndiServerApi`, erases
  the file on success. (Not shown: whatever receives off the link and
  calls `inboundStore.upsert()` on each incoming message — that's the
  receiving counterpart to 3a's `ILinkApi::send` on the far side, and
  is out of scope for this bridge-logic package.) Superseded in
  practice by `saf_local.cpp` for the 1a+1b-combined design (see
  below) — kept as illustration of running 1b as its own separate
  thread/process instead, via the `IIndiServerApi` abstraction, if
  that shape is ever preferred over the combined loop.
- `include/saf_local_config.hpp` + `lib/saf_local_config.cpp` +
  `include/saf_local.hpp` + `app/saf_local.cpp` — a REAL program (not
  illustrative), running 1a and 1b together as a single select()-paced
  thread sharing one TCP connection to `indiserver` (per the design
  discussion: 1a and 1b are both just "the INDI client" talking to the
  same local server, so there's a real benefit to combining them, not
  just simplicity). Talks to the socket directly rather than through
  `IIndiServerApi` — that interface existed to let
  `example_1b_loop.cpp` be written/tested against a swappable stub
  before the real connection mechanism was decided; `saf_local.cpp`
  **is** that real mechanism now, so the abstraction isn't needed
  here. Loop shape:

      (A)   unpack <inbound-link-dir>/sending.zip (delivered by the link
            sender) into the inbound mailbox, replacing older ready.*
            files, BEFORE (C) sends them; every lap, whether or not
            indiserver is connected
      (B)   if the link is up, archive pending outbound mailbox files
            into <outbound-link-dir>/sending.zip (see below); every lap,
            whether or not indiserver is connected
      (C)   check inbound mailbox for pending records
      (C.1) none pending -> (D)
      (C.2) pending -> recompose + send each over the socket, erase
            on success; EAGAIN or a hard send error stops draining
            for this lap rather than busy-looping
      (D)   select() on indiserver's read fd, with a timeout --
            this is what paces the loop; no sleep() anywhere
      (D.1) timeout -> back to (A)
      (D.2) readable -> recv(), feed the persistent LilXML parser,
            decompose any complete messages, upsert into the
            outbound mailbox -> back to (A)

  Deliberately no `select()` on the write side: write-readiness is
  essentially always true on a healthy connection, so it isn't the
  real gating condition — whether the inbound mailbox has anything
  pending is, and that's a plain directory check `FileMailbox`
  exposes directly, not something `select()` can watch.

  **Outbound archiving, step (B)** (`outbound_archiver.hpp/.cpp`,
  `make test-archiver`): bundles the outbound mailbox's pending
  `ready.<type>.<dev>.<prop>.<elem>` files into one zip for a separate
  link-sender process. Archives live in `<outbound-dir>/link/`
  (`--outbound-link-dir`, `-L`), never in the mailbox directory itself. Per call:
  if `link/sending.zip` exists, an archive is already in flight, so do
  nothing except delete orphaned `sending.<...>` files (already inside
  it) and leave `ready.<...>` files alone to keep collapsing
  latest-value-wins; otherwise rename `ready.<...>` → `sending.<...>`,
  write `link/init.zip` (entries named `init.<type>.<dev>.<prop>.<elem>`,
  fsync'd), atomically rename it to `link/sending.zip`, then delete the
  `sending.<...>` sources. The link sender only ever transfers
  `sending.zip` and deletes it once the far end acknowledges. Only
  filenames with exactly five dot-separated fields count as records,
  so stray files (e.g. a `ready.zip`) are ignored. `LinkGate::isUp()`
  (`link_gate.hpp`) gates only this archiving step: vectors from indiserver whose device
  equals the `-n/--name` value (default `saf_local`) are control
  messages, never written to the mailbox; a Text vector with property
  `dump_time`, element `stop_time` sets the stop time to `On` (2^32-1), `Off` (0), or a
  UTC `YYYY-mm-ddTHH:MM:SSZ` time. The link is up while now <
  the stop time; it starts at 0 (down). A Number vector with property
  `dump_count`, element `stop_count` sets the stop count (initially 0): while the
  time window is closed, each archive cycle with a count >= 1 is allowed
  and decrements it. Counts are spent only when something is pending and
  no archive is already in flight. Uses vendored
  `third_party/miniz/` (`miniz.c` + `miniz.h`, MIT, v3.0.2).
  Caveat: the generic `FileMailbox` still claims any `ready.*` file in
  its own directory, so don't put non-record files there.

  **Inbound unpacking, step (A)** (`inbound_unpacker.hpp/.cpp`,
  `make test-unpacker`): the receiving counterpart. The link sender
  delivers `sending.zip` into `<inbound-link-dir>` (`--inbound-link-dir`,
  default `<inbound-dir>/link`). Per call: validate the whole archive
  first (must open as a zip, be non-empty, and every entry must be named
  exactly `init.<type>.<dev>.<prop>.<elem>` — five dot-separated fields,
  no `/`, no duplicates), extract every entry to `inbound/init.<...>`
  (CRC-checked, fsync'd), then — only if everything extracted cleanly —
  rename each to `ready.<...>` (replacing any older value for that key),
  and delete `sending.zip` **last** (that frees the sender to deliver the
  next archive; a crash before it just re-unpacks the same archive
  harmlessly). Because it runs before step (C), a stale `ready.*` still
  waiting in `inbound/` is replaced before indiserver ever sees it. A bad
  archive is moved to `<inbound-link-dir>/rejected.zip.YYYYmmddHHMMSS`
  (UTC) with nothing published, and logged as an error; I/O errors leave
  `sending.zip` in place for a retry. Stale `init.<5 fields>` files left
  by a crash are removed first. Unpacking is not gated on `LinkGate::isUp()`.

  Config split into its own file (`saf_local_config.hpp/.cpp`)
  specifically so it has zero dependency on `liblilxml`/`mailbox.hpp`/
  `indi_xml_bridge.hpp` and can be linked and tested without touching
  the vendored liblilxml source at all — see
  `../test/saf_local_config_test.cpp` (`make test-config`: defaults,
  required-field validation, CLI flags, `--help`, bad input, `-P` and
  `-p` ranges, removed options rejected, link dirs, `-v` levels,
  `-n`). `saf_local.cpp`'s `safer_pass()` itself has its liblilxml
  parsing layer verified for real now too (see "Vendored
  liblilxml/base64 source" below) — what's specifically NOT
  runtime-tested is the socket/`select()` plumbing, since there's no
  running `indiserver` available to connect to in this environment.

  Command-line parameters (all optional — see below; there is no config
  file, the MagAOXApp framework will supply one):

  | Flag | Default |
  |---|---|
  | `-i, --inbound-dir` | `./inbound` |
  | `-n, --name` | `saf_local` |
  | `-o, --outbound-dir` | `./outbound` |
  | `-L, --outbound-link-dir` / `--inbound-link-dir` | `<dir>/link` |
  | `-P, --Port` | `7624` |
  | `-H, --indiserver-host` | `127.0.0.1` |
  | `-p, --loopPause` (ns, >= 0) | `0` |
  | `-l, --mailbox-limit` | `100` |
  | `-r, --reconnect-delay-ms` | `1000` |
  | `-v, --verbose` (repeatable: `-vv`, `-v -v`) | off |

  `-p/--loopPause` is the pause after each lap of the loop, in
  nanoseconds (as in MagAOXApp); step (D)'s
  `select()` timeout is fixed at 100 ms. The option names follow the
  MagAOXApp conventions (`-n/--name`, `-p/loopPause`) so the later
  conversion keeps them.

  `./saf_local` with zero flags now runs immediately against sensible
  defaults (`./inbound`, `./outbound`, port `7624` on `127.0.0.1`) —
  confirmed working: it creates both mailbox directories if they don't
  exist and starts attempting to connect. `validateConfig()` is kept
  as a safety net rather than removed — it still catches an explicitly
  emptied field (e.g. `-i ""`),
  even though hitting that case isn't the normal path anymore.

  **Logging levels** (stderr, via `saf_log.hpp`; library code logs
  through the same logger): `-v` = connection events, `sent ...`,
  `wrote file init.<type>.<dev>.<prop>.<elem>`, `wrote file init.zip`,
  `archived N record(s)...`, skipped messages. `-vv` adds
  `received <tag> <dev>.<prop>.{<elemA>,<elemB>,...}`,
  `renamed "<from>" to "<to>"` and `deleted "<file>"` (filenames only,
  no directory). Errors are always logged.

  Parameters added beyond your original four, worth knowing about:
  `--indiserver-host` (you asked for a port; a "local" indiserver is
  still conventionally reached by address too, default `127.0.0.1`),
  `--mailbox-limit` (bounds how many records `peekPending()` drains
  per lap — protects against one huge backlog monopolizing the loop
  and starving `(D)`), `--reconnect-delay-ms` (indiserver connections
  will drop sometimes; this paces retry attempts rather than
  busy-reconnecting), and `--verbose` (stderr diagnostic logging,
  useful for exactly the kind of manual testing described above).
  Deliberately NOT added: anything daemonization-related (pidfile,
  fork-to-background) or TLS/auth for the indiserver connection — out
  of scope unless indiserver actually needs them.

  `safer_pass()`'s previously-flagged `// VERIFY:` on `parseXMLChunk()`
  is now **confirmed correct**, not just assumed — see "Vendored
  liblilxml/base64 source" below.

## Vendored liblilxml/base64 source

`third_party/liblilxml/lilxml.c`/`.h` and `base64.c`/`.h` are copied
directly from `drbitboy/MagAOX`, branch `dev-resurrector`,
`INDI/liblilxml/` — the actual authoritative source this bridge
targets, not just a header someone pasted in. (Note:
`dev-resurrector` specifically, not `dev` — `dev`'s version of
`lilxml.h` is missing `parseXMLChunk()` entirely, which
`saf_local.cpp` depends on; that turned out to matter, and was caught
by trying `dev` first, seeing the compile break, and re-vendoring from
the correct branch.) Licenses (as stated in each file's own header
comment): `lilxml.c`/`.h` are LGPL v2.1+; `base64.c` is GPL v2+ (no
license header on `base64.h` itself). Worth keeping in mind if
`safer`'s own licensing needs to account for that difference.

This `lilxml.h` is byte-for-byte identical to the one Brian uploaded
earlier in this project (the one `indi_xml_bridge.cpp` and
`saf_local.cpp` were checked against) — confirmed by `diff`. So the
API surface used throughout this bridge was already correct; what's
new here is that `lilxml.c`/`base64.c` (the actual implementations,
not just declarations) are now available to compile and link against,
which let the previously-`// VERIFY:`-tagged `parseXMLChunk()` usage
actually be exercised for real rather than left as an assumption —
and let `saf_local` become a real, fully linked binary for the first
time (see "Building" above).

`../test/lilxml_integration_test.cpp` (`make test-lilxml`) does this:
builds a real `LilXML*` context, feeds it actual XML text through
`parseXMLChunk()`, and confirms `decomposeVector()` correctly extracts
the data. Three cases, all passing:

1. A complete message in one chunk — one element back, values correct.
2. **The scenario this whole VERIFY flag was actually about**: the
   same message split across two separate `parseXMLChunk()` calls at
   an arbitrary mid-message byte. The first call returns zero complete
   elements (correctly incomplete); the second, fed the remainder,
   returns the fully-reassembled element — confirming the `LilXML*`
   context genuinely carries partial-parse state across calls the way
   `saf_local.cpp`'s `(D.2)` step depends on.
3. `recomposeVectorXml()`'s hand-written XML output round-trips back
   through the real parser correctly (confirms it produces genuinely
   valid, parseable INDI XML, not just plausible-looking text).

## `indi_xml_bridge.hpp/.cpp` — liblilxml API status

`decomposeVector()` uses the `liblilxml` C API (`XMLEle*`,
`findXMLAttValu`, `nXMLEle`, `nextXMLEle`, `pcdataXMLEle`). This was
originally written from general knowledge of libindi-family APIs with
every call marked `// VERIFY:`, since the actual MagAO-X headers
weren't reachable that session. Brian has since supplied MagAO-X's own
fork of `lilxml.h` directly, and the code has been corrected against
it:

- `findXMLAttValu`, `pcdataXMLEle`, `nXMLEle`: confirmed exact match.
- `nthXMLEle` **does not exist** in liblilxml — there's no
  index-based child accessor. The original draft's indexed loop was a
  bug; it's been rewritten to use the real (stateful) iterator,
  `nextXMLEle(ep, first)`.

This API surface is now fully confirmed against the actual fork this
bridge targets — no remaining open question on that front.

`recomposeVectorXml()` in the same file does **not** depend on any of
this — it's plain string templating and can be trusted as-is. It now
takes only a `MailboxElement` (no separate bool) and derives the
`def`/`set`/`new` prefix from `el.msg_type`.

## Build dependencies

- C++17 (uses `std::optional`, `std::filesystem`) — the only
  dependency for `mailbox.cpp`/`wire_format.cpp` now that SQLite has
  been removed on this branch.
- `liblilxml` — now vendored in-tree
  (`third_party/liblilxml/lilxml.c`/`.h`, `base64.c`/`.h` — see
  "Vendored liblilxml/base64 source" above), so this is no longer an
  external dependency to separately provide. The Makefile compiles and
  links it automatically; no manual steps needed.

## Not yet implemented

- Whatever receives incoming wire messages off the link and calls
  `inboundStore.upsert()` on them (the receiving counterpart to 3a's
  `ILinkApi::send`) — 3a/the link side is still stubbed
  (`link_api.hpp`'s `StubLinkApi`); `saf_local.cpp` only covers 1a/1b
  (the indiserver-facing side).
- A real `ILinkApi` implementation (link transport mechanism still
  TBD).
- Runtime testing of `saf_local.cpp`'s `safer_pass()` end-to-end —
  `../test/lilxml_integration_test.cpp` now verifies the parsing layer
  for real (`parseXMLChunk()`, split-message reassembly,
  `recomposeVectorXml()` round-tripping), since `liblilxml` is
  vendored in-tree now. What's still unverified is specifically the
  socket/`select()` plumbing itself — no running `indiserver` is
  available in this environment to actually connect to.
- Anything BLOB-related (explicitly out of scope per the design doc).

## MagAO-X app

`magaox/` holds `safer_local`, a `MagAOXApp<false>` wrapper around the same
code (`make libsafer` builds the library it links). `main()` now lives in
`app/saf_local_main.cpp`; `app/saf_local.cpp` has `safer_setup()`,
`safer_init()`, `safer_pass()`, `safer_connected()`, `safer_done()` and
`safer_shutdown()`. See `magaox/README.md` for what is and isn't verified.

