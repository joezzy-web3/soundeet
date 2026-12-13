# Soundeet

![QNX SDP 8.0](https://img.shields.io/badge/QNX%20SDP-8.0-1E3A8A) ![Runs on QEMU](https://img.shields.io/badge/runs%20on-QEMU%20x86__64-6E4FC7) ![Tests 33/33](https://img.shields.io/badge/QNX%20tests-33%2F33%20pass-16A34A) ![Licence MIT](https://img.shields.io/badge/licence-MIT-E3B23C)

### The engine-room alarm system that remembers what happened, even when it fails.

When a ship's generator trips, the engine room doesn't raise one alarm. It raises a dozen. The lube-oil pressure drops, the cooling water heats up, the fuel pressure falls and the steering gear loses power, all within seconds and all flashing at once. The engineer on watch has to work out which one is the cause while the rest scream at them. This is called an **alarm flood**. In the 1994 Texaco Milford Haven refinery explosion, the UK Health and Safety Executive found the two operators faced 275 alarms in the last 11 minutes. The EEMUA 191 alarm guidance asks for fewer than 10 alarms in the first 10 minutes after a major upset.

**Soundeet** is an alarm core for QNX 8.0 that marks the alarm that tripped **first** in each incident (the *first-out*) and holds back the alarms its cause table says follow from it. The engineer sees **3 things to act on instead of 8**. It is also built to keep working when it fails itself. Kill the alarm core in the middle of a blackout, and the QNX supervisor restarts it in about 200 ms. It reloads its alarm list from disk, and nothing the engineer still needs to see is lost. Sensors hold and resend every reading until the core confirms it has saved it.

**▶ Live demo: [soundeet.vercel.app](https://soundeet.vercel.app)**. It's a real run of the core on QNX 8.0: a blackout, a core crash and restart, then an acknowledge. [Jump to the crash](https://soundeet.vercel.app/?t=7). When the QNX VM is running, the same page switches to **live**.

![Soundeet dashboard during a blackout, just after the alarm core was killed and restarted](docs/img/dashboard.png)

> **Judges: 3 minutes, nothing to install.**
> 1. **Watch it handle a blackout.** Open [soundeet.vercel.app/?t=7](https://soundeet.vercel.app/?t=7).
>    - Sensor 10 (main bus voltage) is marked **FIRST-OUT**.
>    - LO pressure, cooling, FO pressure and steering (11–14) are **held back** by it.
>    - The unrelated bilge alarm (15) still gets through.
>    - The headline reads **3 to act on**, with **8 without Soundeet** crossed out.
> 2. **See it survive its own crash.** In the same replay, the alarm core was killed mid-blackout. The status card reads *"Core restarted (pid 29130775 → 29765655) · alarm list restored from disk"*, and the list is identical.
> 3. **Read the proof.** Every claim above is a check in [`tests/run_all.sh`](tests/run_all.sh): 33 checks against the real programs on QNX 8.0, including crash, reboot, save-failure, silent-sensor and cause-table cases. [Sample output below](#tests-33-checks-on-qnx).

## Judge summary

**Problem:** during a plant upset, an alarm system floods the operator with consequences and buries the alarm that came first. It can also lose its own alarm list if it crashes, at exactly the moment it is needed.

**What Soundeet guarantees:**
- **First-out per incident.** In each incident (a cause and its consequences, from a cause table), the alarm that tripped first is marked FIRST-OUT. Soundeet doesn't infer causes; it applies the table the engineers give it. Consequences that arrive within 5 s of their cause are suppressed: still recorded, but not shouted.
- **No alarm is lost to a crash.** A reading is confirmed to its sender only after it is saved crash-safely (temp file, fsync, rename, fsync of the directory). If the save fails, the core still shows the alarm, but answers `EIO`, and the sender keeps the reading and resends it until the save succeeds. Duplicates are dropped by sequence number and run id.
- **A reboot is treated as a gap in observation.** Active alarms come back as **UNVERIFIED** until their sensor reports again. They are never silently cleared or assumed still true.
- **Silent sensors are alarms too.** A sensor that has reported once and then goes quiet for 5 s is flagged **NOT REPORTING**, even across restarts.

**Try it:** [soundeet.vercel.app](https://soundeet.vercel.app) (replay, or live when the VM runs) · [build and run on QEMU](#build-and-run-on-qnx-80-qemu)

**Proof:**
- **QNX tests:** `bash tests/run_all.sh` builds, deploys and runs 33 checks on QNX 8.0 in about 2.5 minutes. Last run: **33 passed, 0 failed**.
- **Recording:** the web recording is real output of `sd_pub` from the QNX core ([`dashboard/recording.json`](dashboard/recording.json)).

**Status:** a working prototype on QNX 8.0 under QEMU. It's a demo, **not class-approved marine equipment** ([what production would need](#limits-and-path-to-production)).

Built for the [QNX Global Hackathon](https://qnx.devpost.com/) (Nov–Dec 2026). The project started on 11 Dec 2026.

## How it works

```mermaid
flowchart LR
  subgraph QNX["QNX 8.0 (QEMU)"]
    SUP["supervisor<br/>posix_spawn + wait()<br/>restarts children"]
    CORE["alarm_core<br/>name_attach(soundeet_core)<br/>MsgReceive loop"]
    S1["sensor 1, 2<br/>MsgSend, hold + resend"]
    GW["udp_gw<br/>UDP :5005 → MsgSend"]
    PUB["sd_pub<br/>SD_GET_LIST 4×/s → JSON"]
    ACK["ack<br/>SD_OP_ACK"]
    DISK[("/tmp/soundeet_state<br/>fsync + rename")]
    SUP --> CORE
    SUP --> S1
    S1 -- "SD_ALARM" --> CORE
    GW -- "SD_ALARM" --> CORE
    ACK -- "SD_OP_ACK" --> CORE
    PUB -- "SD_GET_LIST (read only)" --> CORE
    CORE <--> DISK
    CORE -. "1 s timer pulse<br/>silent-sensor check" .-> CORE
  end
  SIM["sim/blackout.sh<br/>sensors 10–15"] -- UDP --> GW
  PUB -- "ssh stdout" --> BR["dashboard/server.js<br/>127.0.0.1:8080 (SSE)"]
  BR -- "optional: /api/push<br/>secret key" --> WEB["soundeet.vercel.app<br/>live or replay"]
```

- **One brain.** Only `alarm_core` decides alarm states. Everything else sends readings to it, acknowledges through it, or reads from it.
- **Everything is Neutrino message passing.** Sensors and the UDP gateway `MsgSend` an `SD_ALARM` and block until the core replies with `{seq, dup}`. If the core is down, they keep the reading and resend after it comes back.
- **The dashboard can only read.** `sd_pub` asks for a snapshot (`SD_GET_LIST`), and the core replies with a copy of its list. There is no path from the web back to the core.

### Alarm states

| State | Meaning | Becomes |
|---|---|---|
| `normal` | Reading below limit | `ACTIVE-UNACK` when it goes high |
| `ACTIVE-UNACK` | High, the operator hasn't seen it | `active-acked` on ack, `cleared-unack` if it drops first |
| `active-acked` | High, the operator knows | `normal` when it drops |
| `cleared-unack` | Was high, now normal, never acked: the operator must still see it happened | `normal` on ack |
| `suppressed` | High within 5 s of its cause going high (cause table in [`config/causes.conf`](config/causes.conf): 11–14 ← 10, 1 ← 2) | `normal` when it drops |
| `UNVERIFIED-UNACK` / `unverified-acked` | Was active before a reboot, no fresh reading yet | The first fresh reading decides: high → active, normal → cleared / normal |

## What we tested on QNX (33 checks)

`tests/run_all.sh` builds everything with `qcc`, copies it to the VM, starts the supervisor and gateway, and drives real scenarios. Each check reads the core's own log on QNX.

| Area | Checks |
|---|---|
| **Crash mid-blackout** | Killed right after sensor 15 goes active, the core restarts and restores its alarms · the alarm list is identical after the restart · no false reboot detection |
| **First-out per incident** | Sensor 10 is first-out for the blackout, sensor 2 for its test pair · 11–14 suppressed by 10 · sensor 15 waits for an ack with no first-out marker · a second blackout gets its own first-out · an ack during a blackout keeps the first-out |
| **Crash after the blackout** | 10 and 15 stay `cleared-unack`: a crash never "forgets" something the operator hasn't seen · an operator ack clears them |
| **Silent sensors** | 10–15 flagged after the simulator stops · flagged again after a core restart · live sensors 1 and 2 never flagged · "reporting again" when readings return |
| **Save failure** | When saving is blocked, the core warns that a restart would lose the list · a reading it could not save is **not confirmed**: the sensor holds it and resends · it is confirmed once saving works again, and the warning clears · an operator ack made while saving fails is reported as **applied but not saved** (exit 1), and confirmed once saving works |
| **Reboot** | A changed boot time is detected and active alarms are marked unverified · sensor 10 is `UNVERIFIED-UNACK`, still first-out · sensor 15 is `unverified-acked` (the ack is remembered) · unverified + high reading → `ACTIVE-UNACK` · unverified-acked + normal reading → normal · new sensor readings are accepted after a reboot (no false duplicates) |
| **Cause table from a file** | The core loads `config/causes.conf` (5 links) · adding `15 10` and restarting the core makes the bilge alarm (15) held back by the blackout · a sensor listed as its own cause is rejected with the line number and the built-in table is used · chains (a cause that has a cause) are rejected |
| **Logging** | Log files fill while running (line-buffered stdout, so a kill loses nothing) |

<a id="tests-33-checks-on-qnx"></a>
Sample output, run on 13 Dec 2026:

```
== phase 1: crash during and after a blackout, silent sensors, acks
  PASS  log files fill while running (no buffering)
  PASS  crash mid-blackout: core restarts and restores its alarms
  PASS  crash mid-blackout: alarm list identical after restart
  PASS  first-out per incident: sensor 10 for the blackout
  ...
== phase 2: reboot (simulated by changing the boot time in the save file)
  PASS  reboot detected, active alarms marked unverified
  ...
  PASS  after reboot: new sensor readings accepted (no false duplicates)

== phase 3: cause table from a config file
  PASS  changed cause table is used after a core restart (6 links)
  ...

== 33 passed, 0 failed
```

The reboot handling was also checked with a real power-off of the VM. After it, the core reported *"reboot since save … 2 active alarms unverified"*, and each alarm settled correctly on its first fresh reading.

## How Soundeet uses QNX 8.0

| QNX technology | What it does in Soundeet | Where |
|---|---|---|
| **QNX SDP 8.0, `qcc -Vgcc_ntox86_64`** | Builds all six programs for x86_64 QNX | [`tests/run_all.sh`](tests/run_all.sh), [`dashboard/start.sh`](dashboard/start.sh) |
| **`mkqnximage` + QEMU (QNX Everywhere)** | The target: a QNX 8.0 VM with a fixed IP on a host bridge | [build steps](#build-and-run-on-qnx-80-qemu) |
| **Neutrino message passing: `name_attach` / `name_open`, `MsgReceive` / `MsgSend` / `MsgReply` / `MsgError`** | Every reading, ack and snapshot request is a synchronous message to the core. A sender is unblocked only when the core has processed and saved the reading. That reply *is* the delivery receipt. | `main()` in [`core/alarm_core.c`](core/alarm_core.c); [`core/sensor.c`](core/sensor.c); [`core/udp_gw.c`](core/udp_gw.c); [`core/sd_pub.c`](core/sd_pub.c) |
| **Pulses + `timer_create` (`SIGEV_PULSE_INIT`, `ConnectAttach(_NTO_SIDE_CHANNEL)`)** | A 1 s timer pulse into the core's own channel drives the silent-sensor check, with no extra thread | `main()` and `check_silent()` in [`core/alarm_core.c`](core/alarm_core.c) |
| **System page: `SYSPAGE_ENTRY(qtime)->boot_time`, `ClockCycles()`** | Detects that a save came from an earlier boot (→ UNVERIFIED), and mixes into the sender run ids (`/dev/urandom` returns zeros on this target) | `load()` in [`core/alarm_core.c`](core/alarm_core.c); `sd_run_id()` in [`core/soundeet.h`](core/soundeet.h) |
| **`posix_spawn` + `wait`** | The supervisor restarts the core and sensors when they die | [`core/supervisor.c`](core/supervisor.c) |
| **`_IO_CONNECT` / `_IO_MAX` message ranges** | Custom message types above `_IO_MAX`, connect messages accepted, anything else refused with `ENOSYS` | [`core/soundeet.h`](core/soundeet.h), [`core/alarm_core.c`](core/alarm_core.c) |
| **`pidin`, `/proc/<pid>/as`** | Tests and scripts find and stop only the Soundeet programs they started, by pid and owner | [`tests/run_all.sh`](tests/run_all.sh), [`dashboard/start.sh`](dashboard/start.sh) |

## Build and run on QNX 8.0 (QEMU)

**You need:**
- Linux (we used Ubuntu on WSL2)
- QNX SDP 8.0, installed through QNX Everywhere (free non-commercial licence)
- QEMU
- Node.js 20+, only for the dashboard

**1. Make and start the VM** (once). We built a QEMU x86_64 image with `mkqnximage` and gave it a fixed IP on a `virbr0` host bridge:

```bash
bash scripts/net-up.sh                     # creates the virbr0 bridge (after every WSL restart)
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/soundeet-vm && cd ~/soundeet-vm
mkqnximage --type=qemu --arch=x86_64       # asks for your ssh public key for qnxuser
mkqnximage --run                           # keep this terminal open; wait for "Startup complete"
```

Then, as root at the QNX prompt, fix the address once. `start_net.sh` reads it at every boot:

```sh
printf 'HOSTNAME=noname\nIP_ADDR=192.168.122.10/24\nTIME_SERVERS=pool.ntp.org\n' > /etc/settings/network
```

Alternatively, pass `--ip=192.168.122.10/24` to `mkqnximage` when you build. Check the VM with `ssh qnxuser@192.168.122.10 uname -a`.

**2. Run every test** (builds, deploys, runs 33 checks, then stops everything it started):

```bash
bash tests/run_all.sh                      # ends with "== 33 passed, 0 failed"
bash tests/run_all.sh --stop               # only stop Soundeet programs on QNX
```

**3. Watch it live:**

```bash
bash dashboard/start.sh                    # builds, deploys, starts Soundeet, opens http://127.0.0.1:8080
bash sim/blackout.sh                       # in another terminal: the blackout scenario
```

`Ctrl-C` in the first terminal stops the dashboard and the QNX programs it started.

**4. By hand** (what the scripts do):

```bash
source ~/qnx800/qnxsdp-env.sh && cd core
for p in alarm_core sensor ack supervisor sd_pub; do qcc -Vgcc_ntox86_64 -Wall -o $p $p.c; done
qcc -Vgcc_ntox86_64 -Wall -o udp_gw udp_gw.c -lsocket
scp alarm_core sensor ack supervisor udp_gw sd_pub qnxuser@192.168.122.10:/tmp/
ssh qnxuser@192.168.122.10 'cd /tmp; nohup ./supervisor </dev/null >sup.log 2>&1 & nohup ./udp_gw </dev/null >gw.log 2>&1 &'
QNX=192.168.122.10 bash ../sim/blackout.sh
ssh qnxuser@192.168.122.10 'tail -40 /tmp/sup.log'   # the alarm list after each change
ssh qnxuser@192.168.122.10 /tmp/ack                  # acknowledge all
```

**Settings (environment variable names):**
- `SOUNDEET_QNX`: the VM login (default `qnxuser@192.168.122.10`)
- `QNX_SDP_ENV`: the SDP env script (default `~/qnx800/qnxsdp-env.sh`)
- `PORT`: the dashboard port (8080)
- `QNX`: the target IP for `sim/blackout.sh`
- `SOUNDEET_RELAY_URL` and `SOUNDEET_PUSH_KEY`: optional, to relay live data to the website. They're kept in a private, git-ignored `.env`.

## The dashboard

The same page ([`dashboard/index.html`](dashboard/index.html)) runs three ways:

| Where | Data |
|---|---|
| `http://127.0.0.1:8080` (from `dashboard/start.sh`) | Live, streamed from `sd_pub` over ssh with Server-Sent Events |
| [soundeet.vercel.app](https://soundeet.vercel.app) while the bridge relays | **Live**, pushed once a second to `/api/push` (secret key) and read from `/api/live` (Redis) |
| [soundeet.vercel.app](https://soundeet.vercel.app) otherwise | **Recording**: a real run, labelled as such, in a loop. `?t=SECONDS` jumps in. |

What the page shows:
- an engine-room cutaway with live sensor dots and cause lines;
- the 'to act on' count against 'without Soundeet';
- incident tiles and a heatmap of every sensor's state per 0.5 s;
- bus voltage, alarm events, and the alarm list.

It also has these safety features:
- **Never colour alone:** every state is spelled out in words.
- **Banners** for *no data from QNX*, *Alarm Core not answering* and *core cannot save its list*.
- **The last known list stays visible**, dimmed, while the core is down.

![Phone view](docs/img/phone.png)

## Repository layout

| Path | What it is |
|---|---|
| [`core/alarm_core.c`](core/alarm_core.c) | The alarm core: states, cause table, first-out, suppression, crash-safe save and load, reboot detection, silent sensors, snapshot reply |
| [`core/soundeet.h`](core/soundeet.h) | Message types and structs shared by every program; `sd_run_id()` |
| [`core/sensor.c`](core/sensor.c) | Test sensors 1 and 2: hold and resend until acknowledged |
| [`core/udp_gw.c`](core/udp_gw.c) | UDP port 5005 → `SD_ALARM` messages, resending until acknowledged |
| [`core/supervisor.c`](core/supervisor.c) | Starts and restarts the core and sensors |
| [`core/ack.c`](core/ack.c) | Operator acknowledge (`/tmp/ack [sensor]`) |
| [`core/sd_pub.c`](core/sd_pub.c) | Read-only snapshot publisher for the dashboard |
| [`sim/blackout.sh`](sim/blackout.sh) | The blackout scenario over UDP (sensors 10–15) |
| [`config/causes.conf`](config/causes.conf) | The cause table: one `EFFECT CAUSE` pair per line, copied to `/tmp/soundeet_causes.conf` on QNX |
| [`tests/run_all.sh`](tests/run_all.sh) | All 33 checks on QNX |
| [`dashboard/`](dashboard/) | Bridge (`server.js`), page, start script, web functions (`api/`), recording |
| [`gate/gate.c`](gate/gate.c) | Day-1 check that `name_attach` / `MsgSend` work on the VM |
| [`scripts/net-up.sh`](scripts/net-up.sh) | Recreates the host bridge for the VM |

## Design decisions

- **The reply is the receipt.** QNX's synchronous `MsgSend` means a sender knows the core has the reading, and has saved it, once `MsgSend` returns. We didn't need a queue or a broker.
- **Save before you confirm.** The core replies `EOK` only after the new file is written, flushed with `fsync`, renamed into place and its folder synced too, so the rename survives a power cut. If any step fails, the save counts as failed. If a filesystem cannot sync a folder at all, the core says so once in its log rather than claim more than it can. A crash at any moment leaves either the old list or the new one, never half a file, and no confirmed reading is lost. If the disk fails, the alarm is still shown at once (a full disk must never hide an alarm), and the sender keeps the reading until it can be saved.
- **First-out per incident, not global.** An earlier unrelated alarm (the test pair) must not steal the first-out of a blackout. Our first version did exactly that, and a test caught it.
- **A reboot proves nothing either way.** After a reboot, alarm times and sequence numbers from the old boot are meaningless. So the alarms are kept, but as UNVERIFIED, until a fresh reading decides.
- **Run ids, not pids.** Pids repeat, above all after a reboot, and a repeated id would make the core drop fresh readings as duplicates. `/dev/urandom` returns zeros on this target, so run ids mix `CLOCK_REALTIME`, `ClockCycles()` and the pid.
- **A bad cause table is refused whole.** The core reads `config/causes.conf` at start. If any line is wrong (bad format, a number outside 0–63, a sensor causing itself, an effect listed twice, or a chain), it says which line and why and uses the built-in table. Half a table could silently hide a real alarm.
- **The web can look but not touch.** The dashboard path is read-only. Acknowledging from the dashboard is planned with per-occurrence ids, so an operator can never acknowledge an alarm they haven't seen.

## Limits and path to production

- **The cause table is a plain file, read at start.** It is checked, but nobody signs it off. A real ship needs it reviewed and approved by the vessel's engineers, with changes logged. Changing it needs a core restart; each effect has one cause, and chains are not allowed.
- **The sensors are simulated** (UDP and test programs). The next step is a real input: the QNX Sensor Framework, or a Modbus or NMEA gateway.
- **Acknowledging is only possible from QNX for now** (`/tmp/ack`). Dashboard acks with occurrence ids are next, followed by demo buttons to start a blackout and crash the core from the page.
- **The supervisor is simple.** It restarts a dead child after a fixed 200 ms, with no backoff and no restart limit. A production supervisor needs both, plus an alarm when a component keeps dying.
- **While saving fails, the UDP gateway holds its current reading** and forwards nothing else until it's saved. That's safe (nothing confirmed is lost), but other sensors wait behind it.
- **There is one core.** A real installation needs a redundant pair, and certification against class rules (DNV, ABS, Lloyd's Register) and IEC 62682 / ISA-18.2 alarm management. Soundeet is a demo and is **not class-approved**.

## Licence

[MIT](LICENSE) © 2026 joezzy-web3
