# ptouch-setup-helper

The privileged half of "Set up the printer", for a P-touch Studio that runs without root. Example: the hosted designer in a rootless container on a server.

Normally the setup dialog runs `bluetoothctl` itself and does the root steps through `pkexec`. With `PTOUCH_SETUP_HELPER=/path/to/helper.sock` it sends those steps to this helper instead:

- scan and pair;
- bind `/dev/rfcommN` on a fixed adapter;
- create the CUPS queue.

The command-line `ptouch-studio scan`, `check` and `setup` use the helper the same way.

## What it will do

The protocol is one JSON request per line and one JSON reply per line. These are the only operations:

| request | does |
|---|---|
| `{"op":"status"}` | Reports the adapter, the configured printer (paired/trusted/connected), the RFCOMM port and service, the queue, and whether a driver is installed. |
| `{"op":"scan","seconds":12}` | Discovers devices on the configured adapter (1–20 s). Returns only names matching `PTOUCH_NAME_PATTERN`. |
| `{"op":"pair","mac":"…"}` | Pairs and trusts the device. Only works for a printer the helper's own scan found in the last 10 minutes. |
| `{"op":"setup","mac":"…","channel":0}` | Requires a paired printer. Finds the serial-port channel over SDP (`0`), or uses 1–30 if given; it never guesses. Writes `/etc/ptouch/rfcomm.env`, then restarts `ptouch-rfcomm.service`, which runs `rfcomm -i <adapter> bind …`. If a driver for `PTOUCH_MODEL` is installed, it also creates the CUPS queue `rfcomm:/dev/rfcommN`. |
| `{"op":"forget","mac":"…"}` | Releases the port, removes the queue, and untrusts and removes the pairing. |

**Limits:**
- One adapter only; the controller is selected by its address in every `bluetoothctl` session.
- No shell, and no free-form `bluetoothctl` commands.
- A MAC must match `^[0-9A-F]{2}(:[0-9A-F]{2}){5}$`, after upper-casing, before it reaches any command line.
- Unknown fields are refused, and so is any request over 4 KB.
- The caller's uid (`SO_PEERCRED`) must be in `PTOUCH_ALLOWED_UIDS`, in addition to the socket's 0600 owner check.
- One request is handled at a time, and each one is logged to the journal.

## Files

- `ptouch-setup-helper`: the helper. Python 3 standard library only. Install it at `/usr/libexec/ptouch-studio/ptouch-setup-helper`, mode 0755, owned by root.
- `ptouch-setup-helper.socket` / `.service`: socket-activated, the service runs as root with systemd sandboxing. Edit `SocketUser` and the path for your host.
- `ptouch-setup.tmpfiles.conf`: creates the socket directory owned by that user. If systemd created it, root would own it and the user could not reach the socket.
- `ptouch-rfcomm.service`: the port. Install it in `/etc/systemd/system/` and enable it once (`systemctl enable ptouch-rfcomm.service`). It does nothing until setup writes `/etc/ptouch/rfcomm.env`. The sandboxed helper cannot enable units itself. It only restarts this one, and it warns when the unit is not enabled.
- `setup-helper.env.example`: copy it to `/etc/ptouch/setup-helper.env` and set the adapter and its address.
- The driver: ChickenParts/printer-driver-ptouch (GPL, a separate repository) has `rastertoptch` and a pre-generated PT-D610BT PPD (`ppd/`, with install notes). Without it, setup still pairs the printer and binds the port, then says the driver is missing.
- The CUPS backend `rfcomm` is built from `src/CupsBackend.cpp`. It is plain C++ with no Qt: `g++ -O2 -o rfcomm src/CupsBackend.cpp`. Install it in the CUPS backend directory, mode 0700, owned by root.

## Tests

```
python3 tools/setup-helper/test_setup_helper.py
```

The tests run the real helper on a socket. `bluetoothctl`, `busctl`, `sdptool`, `systemctl` and the CUPS tools are replaced by stand-ins that record every command line. They cover:

- the allow-list: op, fields, MAC shape, seconds and channel ranges, request size, caller uid;
- scan-gated pairing;
- the setup and forget flows;
- no channel guessing;
- a missing driver.
