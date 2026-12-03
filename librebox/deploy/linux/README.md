# Running zone servers on Linux (Proxmox LXC)

`LibreboxServer` is a single statically linked x86-64 file with no GPU or
library dependencies, built for SSE4.2 so it runs on Sandy Bridge-era Xeons
(HPE ProLiant Gen8) and newer. One zone is one server process.

## Build

On any Linux machine or WSL with `build-essential` and `cmake`:

```
librebox/build_server_linux.sh   # -> librebox/dist-linux/LibreboxServer and LibreboxBot
```

## Install in a container

Any distro with systemd works (Debian 12 template is a good default).

```
./install.sh /path/to/LibreboxServer dovedale-central /path/to/zone/scripts
```

That creates a `librebox` system user, installs the binary to
`/opt/librebox/`, the `librebox-zone@.service` unit, and for the zone:

| Path | Contents |
| --- | --- |
| `/etc/librebox/<zone>.env` | `LIBREBOX_ARGS`: port, player limit, script folder |
| `/srv/librebox/<zone>/game/` | the zone's `.lua` scripts (`--path game`) |

Manage it with `systemctl {start,stop,restart} librebox-zone@<zone>` and read
logs with `journalctl -u librebox-zone@<zone> -f`. Stopping sends SIGTERM,
which disconnects players cleanly; the unit restarts the server if it crashes.

## Sizing

- Zone servers default to `--physics-threads 0`: all work on one core, so a
  host's core count is roughly how many busy zones it can run. Give each LXC
  container 1 core (2 for the busiest zones) and 256-512 MB RAM to start with,
  then adjust from real measurements.
- Each zone needs its own UDP port if containers share an IP. With one IP per
  container (bridged), every zone can use the default 53640.

Measured on a desktop CPU in WSL: one zone running
`examples/replication-test.lua` (about 1,000 parts, a moving train) with 30
`LibreboxBot` players used 3% of one core and 10 MB of RAM. Expect a Gen8 Xeon
to need two to three times the CPU. Measure your own zones the same way:

```
for i in $(seq 1 30); do ./LibreboxBot --connect <zone-ip> --orbit $((i * 50)) --duration 120 & done
```

## Command line

```
LibreboxServer --help
```
