# safer_local as a MagAO-X app

`safer_local.hpp` / `safer_local.cpp` wrap saf_local in a `MagAOXApp<false>`
(not an INDI driver; it stays a client of the local indiserver over TCP),
modeled on `apps/xindiserver/xindiserver.hpp` from
`btcarcich/resurrector-with-minMaths` @ `27bf45b`.

| Routine | What it does |
|---|---|
| `safer_local()` | `m_loopPause` = 0.1 s (no `m_configBase`: the config file is `<name>.conf` only) |
| `setupConfig()` / `loadConfig()` | `config.add(...)` / `config(...)` for the options below |
| `init_safer_local()` | builds `saf::Config`, validates it, routes stderr into a pipe, starts the log thread, calls `saf::safer_setup()` |
| `_saferLogThreadStart()` / `saferLogThreadStart()` / `saferLogThreadExec()` | log-capture thread: reads the pipe, one line at a time |
| `processSaferLog()` | `"<name>: msg"` -> `log<text_log>("safer: msg")`; `ERROR:` lines at `LOG_ERROR`, the rest `LOG_INFO` |
| `appStartup()` / `appLogic()` / `appShutdown()` | init / one `saf::safer_pass()` + CONNECTED or NOTCONNECTED state / `saf::safer_shutdown()`, stop the log thread, restore stderr |

Options (config file keys at top level; command line `--key=value`): `inboundDir`,
`outboundDir` (default `<sysPath>inbound`, `<sysPath>outbound`), `outboundLinkDir`,
`inboundLinkDir`, `Port` (`-P`, 7624), `Host`, `mailboxLimit`, `reconnectDelayMs`,
`safer.v` (`-v`, `-vv`, or `v=1,2` under `[safer]`). Name = the framework's
`-n/--name`; the pause between laps = the framework's `loopPause` (`-p`, ns).

## Config files

`config/safer_ground.conf` and `config/safer_flight.conf` (install in
`/opt/MagAOX/config/`, run as `safer_local -n safer_ground` etc.) differ only in
the app name. Directories are `/opt/MagAOX/sys/<name>/{inbound,outbound}` with the
archive directories in their `link/` subdirectories.

## Install and first start

Observed on a MagAO-X machine (account `xsup`, group `xsup`, umask `002`):

- Install the binary setuid root, as for other MagAO-X apps. In
  `MagAOX/apps/safer_local/`, `make install` does this, running
  `sudo install safer_local /opt/MagAOX/bin --mode=4755 --owner=root`
  (the command as reported by the app's author; the Makefile's install rule
  was not inspected here). `MagAOXApp` steps down to the real uid at startup and elevates only to create
  `/opt/MagAOX/sys/<name>/` and its `pid` file (`mkStatusDir()`, `lockPID()`).
- No manual directory creation is needed. The elevated `mkdir` makes
  `sys/<name>/` owned `root:xsup`; with umask 002 the mode is `775`, so the app,
  running as `xsup`, creates `inbound/`, `outbound/` and the link directories
  through group write. With a umask of 022 the mode would be `755` and those
  creations would fail (inferred from the mode arithmetic; not tested).
- The very first start prints three lines from the resurrector, not from
  `safer_local`:
  `MagAOXPathUtils::make_dirs, mkdir error: Permission denied`,
  `MagAOXPathUtils::make_dirs, outside loop: Permission denied` and
  `ERROR: stdout_stderr_redirect('<name>'); lasttep=1; errno=13[Permission denied]`.
  The resurrector redirects the app's stdout/stderr into `sys/<name>/outputs`
  before the app exists to create `sys/<name>/`, and runs unprivileged. The app
  starts anyway; later starts redirect normally.
- The link directories are created lazily by the archiver and unpacker (`create_directories`
  in `archiveOutbound` / the unpacker), so `outbound/link` may not exist until the
  first pass that reaches them. Not checked against every code path.

## Build

Not wired into the MagAO-X build. To try it: build the library (`make libsafer` in
`indi-saf-cpp/`, giving `build/libsafer.a`), put `safer_local.hpp/.cpp` in
`MagAOX/apps/safer_local/` with a Makefile like xindiserver's, add
`-I<safer>/indi-saf-cpp/include -I<safer>/indi-saf-cpp/third_party/liblilxml`
to the compile flags, and link `libsafer.a`.

## Verification status

- Syntax-checked, and exercised end to end (startup, three laps with no indiserver,
  shutdown), only against a stand-in for `libMagAOX` that I wrote from reading
  `xindiserver.hpp` and `MagAOXApp.hpp`. NOT compiled against the real libMagAOX.
- Not verified against the real framework: the `config.add(...)` argument order and
  `config.verbosity("safer.v")` use (copied from xindiserver), `stateCodes::CONNECTED`
  / `NOTCONNECTED`, `logPrio::LOG_ERROR`, and whether the framework calls
  `appShutdown()` after a failed `appStartup()` (the destructor stops the log thread
  either way).
- The operator controls `dump_time` / `dump_count` still arrive as INDI vectors from
  indiserver for the device named by `-n/--name`; nothing in this app defines that device.
