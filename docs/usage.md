# Using OpenTM

## The pieces

| | |
|---|---|
| `opentm_app` | the GUI |
| `opentm_cli` | one-shot headless driver for scripting |
| `opentm_server` | holds console sessions so several clients can share them |
| `opentm_tray` | tray icon supervisor; owns the server's lifetime |

Running `opentm_app` starts all three. Whichever you launch brings up the rest, so there is no wrong entry point - the window starts the tray with `--no-gui` because it is already the window.

```
opentm_tray ──┬── opentm_server     sessions, outlive the window
              └── opentm_app        the window
```

If a console is still connected when you close the window, it asks whether to keep the connection in the background or to disconnect and exit; Preferences can fix the answer. A kept connection stays with the tray, and reopening the window from there picks the session back up. With no console connected, the tray and the server end with the window, unless another program such as the debugger is using them. A second `opentm_app` raises the existing window instead of adding another. Quitting from the tray shuts the whole set down, and killing the tray outright still takes the server with it (`--exit-with-owner`), so nothing is left holding a console.

`opentm_app --standalone` skips all of that and owns its sessions in one process; they end when the window closes. The same switch lives in Preferences, for people who would rather nothing ran in the background.

The GUI drives one session per target, so several consoles can be connected at once and the panels follow whichever is selected. Output from the others is buffered and replayed when you switch back.

The debugger, `opentm_dbg`, goes through the same server. Tools > Select Target has the targets stored in the target manager and the consoles that are open on the server; "Other Address..." is for one that is neither. Choosing one only selects it, Attach connects. The window title shows it, and the next start has it selected again. `--target` attaches right away, with the name of a stored target or an address, and so does the only console that is open on the server. Targets are added and edited in the target manager only. The debugger also uses its console font. Closing the debugger asks about a connected console in the same way as the target manager, unless that or another program is using it as well.

The debugger can load a program or pick a running one from the command line:

```sh
opentm_dbg --list-targets
opentm_dbg --target PS3Dev --load build/game.self --reset -- arg1 "arg 2"
opentm_dbg --target PS3Dev --process game
```

`--load` waits until the console is ready and stops at `main()`, or at the first instruction with `--stop-at-entry`. It asks before it ends a running program. `/app_home` is the folder of the program, unless `--serve` names another one it is in. `--reset` restarts the console first, in the way chosen at the Reset button. `--process` takes a file name, with or without the extension, or a process id, and waits for the program if it is not running yet. Without `--target`, both use the only console open on the server, or the one selected last.

The Console of the target manager and the TTY pane of the debugger are the same: "All" has everything, "Program" what a program prints (PPU, PPU (STDERR) and SPU), and any other stream gets a tab as soon as something arrives on it. The stdout of a PSL1GHT program arrives as PPU (STDERR), its stderr as SPU.

## One console, one owner

The console tracks protocol registration per TCP connection, and it will not give `DBGP` or `DFMP` to a second connection while a first one holds a session. While one program is connected directly, no other can have that console.

OpenTM says so plainly rather than hanging, the console's refusal is otherwise silent, and every later request just comes back `NOPROTO`.

Anything needing concurrent access - or a session that outlives a window - goes through `opentm_server`, which speaks line-delimited JSON over a local socket. See [the server protocol](rpc-protocol.md). Mutating verbs are refused unless it is started with `--allow-mutating`, which the tray does because the GUI cannot load, install, reset or power a console otherwise. Both listeners are loopback-only.

To point the GUI at a server you started yourself:

```sh
opentm_server --allow-mutating &
opentm_app --server 127.0.0.1:4300
```

A crashed client is harmless: the socket closes and the console frees everything. The awkward case is a client that stays connected and stops answering, a sleeping laptop, a partitioned network, which holds the console until the CP reaps the connection after some time.

## Scripting with `opentm_cli`

On macOS `opentm_cli`, like `opentm_server` and `opentm_dbg`, is inside the app, in `/Applications/OpenTM.app/Contents/MacOS/`.

`opentm_cli` does what it is asked, and exits. It says at the start which of the two ways it takes:

- If the session server of the tray runs, because `opentm_app` or `opentm_dbg` is open or was left in the background, it goes through that one. The console stays connected there when it exits, also if it was not connected before.
- Otherwise it opens its own connection and closes it at the end. It starts no server and leaves nothing running, which suits a build step or a CI job. No other program can have the console meanwhile.

`--target` is the name of a target stored in the target manager, or an address with an optional port, as for `opentm_dbg`. For an address, port and type come from the stored target if there is one, or from the session server if it has that console open; otherwise port 1000 means a DEX, and anything else a DECR on port 8530. `--port` and `--type` say it explicitly. `--host` is the old name of `--target` and will go away.

A program given to `--load` is served from its own folder, unless `--serve` names one.

A post-build step that runs the thing you just compiled and reports whether it passed:

```sh
opentm_cli --target 192.0.2.10 --serve build \
           --reset --load build/game.self \
           --pass-on "RESULT: OK" --fail-on "ASSERT|FATAL" \
           --tty-out run.log
```

Nothing is copied to the console. `--serve` exposes a host directory as `/app_home/`, and a host-side path given to `--load` is rewritten to `/app_home/<name>`, so the console pulls the executable at load time and every run uses the current build.

To use a program on the console like one on this computer, `--stdio` writes what it prints to stdout and stderr, and stays until it has ended:

```sh
opentm_cli --target PS3Dev --serve build --load build/game.self --stdio psl1ght --quiet > out.txt 2> err.txt
```

`psl1ght` or `sdk` says what the program is built with, because a PSL1GHT program uses the stream for its stdout that the SDK has for stderr. The messages of `opentm_cli` go to stderr, with `--quiet` only errors. Without `--load` it shows what is printed until Ctrl+C. The exit code is that of `opentm_cli`; the console does not report the one of the program.

`--reset` combined with `--load` reboots first and holds the load until the debug agent is back, rather than firing it at a console on its way down.

The Reset button of the target manager and of the debugger has a drop-down with the type of reset and the mode the console comes up in. "Reset target" in the load dialog uses the same choice. The target manager keeps it per target, the debugger for itself.

| type | what restarts |
| --- | --- |
| Quick Reset (Soft / Hard) | the game system, after a shutdown / at once |
| Full Reset (Soft / Hard) | the whole console, after a shutdown / at once |

Nothing can be loaded or debugged in Release Mode, so a load with a reset into it is refused.

The run ends when the console's own output matches `--pass-on` or `--fail-on`, not after a fixed wait. `--wait-agent` holds the other actions until the debug agent is up - after a power on, say - and `--run-timeout` bounds the whole thing.

### The exit code reports the operation, not the connection

| code | meaning |
|---|---|
| 0 | everything asked for succeeded |
| 1 | usage error |
| 2 | could not reach the console, or the session never came up |
| 3 | timed out waiting for the agent, a reply or a pattern |
| 4 | the console refused an operation (lv2 status, transfer result) |
| 5 | `--fail-on` matched |

A load that the console rejects exits 4, not 0. That is the difference between a build step that catches a broken executable and one that does not.

### Verbs

| | |
|---|---|
| run | `--load SELF`, `--install PKG`, `--ps` |
| files | `--ls PATH`, `--upload HOST:KIT`, `--download KIT:HOST`, `--mkdir PATH`, `--rm PATH`, `--mv FROM:TO`, `--chmod MODE:PATH`, `--touch PATH` |
| power | `--power-on`, `--power-off [--force]`, `--reset`, `--wol --mac MAC` |
| settings | `--settings-refresh`, `--settings-apply FILE`, `--settings-commit` |
| output | `--tty-out FILE`, `--quiet`, `--pass-on RE`, `--fail-on RE` |
| timing | `--timeout`, `--run-timeout`, `--linger`, `--wait-agent` |

`--help` lists them all. Actions run in a fixed order whatever order you write
them in, so one invocation can create a directory, upload into it and list the
result.

Power control does not need a debug session, the communications processor (DECR-1000 only) answers with the console off - so `--power-on --wait-agent --load ...` works from cold.

### Two traps

**Git Bash rewrites unix looking arguments.** MSYS turns `/dev_hdd0/` into `C:/Program Files/Git/dev_hdd0/` before the CLI ever sees it. Export `MSYS_NO_PATHCONV=1` first.

**`/dev_hdd0` itself is not writable.** A `--mkdir /dev_hdd0/thing` is answered with success and creates nothing, and a later upload into it fails with `result=0x4`. Use a subdirectory such as `/dev_hdd0/game_debug`.