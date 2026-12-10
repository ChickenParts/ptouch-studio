#!/usr/bin/python3
"""Tests for ptouch-setup-helper: the real helper on a socket, with stand-ins for
bluetoothctl, busctl, sdptool, systemctl and the CUPS tools that record every
command line they get.   python3 tools/setup-helper/test_setup_helper.py"""
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
HELPER = os.path.join(HERE, "ptouch-setup-helper")
PRINTER = "AA:BB:CC:DD:EE:01"
PHONE = "AA:BB:CC:DD:EE:02"
ADAPTER = "58:04:4F:61:92:0B"

FAKES = {
    # Records stdin; lists a printer and a phone; "pair X" marks X paired.
    "bluetoothctl": r'''#!/bin/sh
while IFS= read -r line; do
  echo "$line" >> "$FAKE/bluetoothctl.log"
  case "$line" in
    devices) echo "Device AA:BB:CC:DD:EE:01 PT-D610BT4521"; echo "Device AA:BB:CC:DD:EE:02 Someone's phone" ;;
    "pair "*) touch "$FAKE/paired-${line#pair }"; echo "Pairing successful" ;;
    "trust "*) touch "$FAKE/trusted-${line#trust }"; echo "Changing ${line#trust } trust succeeded" ;;
    "remove "*) rm -f "$FAKE/paired-${line#remove }" "$FAKE/trusted-${line#remove }" ;;
  esac
done
''',
    "busctl": r'''#!/bin/sh
echo "busctl $*" >> "$FAKE/commands.log"
path=$3; prop=$5
mac=$(echo "$path" | sed -n 's|.*/dev_||p' | tr _ :)
case "$prop" in
  Powered) echo "b true" ;;
  Paired) [ -e "$FAKE/paired-$mac" ] && echo "b true" || echo "b false" ;;
  Trusted) [ -e "$FAKE/trusted-$mac" ] && echo "b true" || echo "b false" ;;
  Connected) echo "b false" ;;
  Name) echo 's "PT-D610BT4521"' ;;
esac
''',
    "sdptool": '#!/bin/sh\necho "sdptool $*" >> "$FAKE/commands.log"\n[ -e "$FAKE/no-sdp" ] || echo "    Channel: 1"\n',
    "systemctl": '#!/bin/sh\necho "systemctl $*" >> "$FAKE/commands.log"\n[ "$1" = is-active ] && echo active\n'
                 'if [ "$1" = is-enabled ]; then [ -e "$FAKE/unit-disabled" ] && echo disabled || echo enabled; fi\nexit 0\n',
    "lpstat": '#!/bin/sh\necho "lpstat $*" >> "$FAKE/commands.log"\n[ -e "$FAKE/queue" ] && echo "printer $2 is idle." && exit 0\nexit 1\n',
    # The line openSUSE's CUPS prints for the ChickenParts driver's PPD
    # (ppd/Brother-PT-D610BT-ptouch-pt.ppd in /usr/share/cups/model/ptouch-driver/).
    "lpinfo": '#!/bin/sh\n[ -e "$FAKE/no-driver" ] && exit 0\necho "ptouch-driver/Brother-PT-D610BT-ptouch-pt.ppd Brother PT-D610BT Foomatic/ptouch-pt (recommended)"\n',
    "lpadmin": '#!/bin/sh\necho "lpadmin $*" >> "$FAKE/commands.log"\ntouch "$FAKE/queue"\n',
    "cupsenable": '#!/bin/sh\necho "cupsenable $*" >> "$FAKE/commands.log"\n',
    "cupsaccept": '#!/bin/sh\necho "cupsaccept $*" >> "$FAKE/commands.log"\n',
}


class HelperTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="ptouch-helper-")
        self.fake = os.path.join(self.dir, "bin")
        self.etc = os.path.join(self.dir, "etc")
        os.makedirs(self.fake)
        os.makedirs(self.etc)
        for name, body in FAKES.items():
            path = os.path.join(self.fake, name)
            with open(path, "w") as f:
                f.write(body)
            os.chmod(path, 0o755)
        self.write_config(os.getuid())
        self.start()

    def write_config(self, uid):
        with open(os.path.join(self.etc, "setup-helper.env"), "w") as f:
            f.write(f"PTOUCH_ADAPTER=hci1\nPTOUCH_ADAPTER_ADDRESS={ADAPTER}\nPTOUCH_NAME_PATTERN=^PT-D610BT\n"
                    f"PTOUCH_MODEL=PT-D610BT\nPTOUCH_QUEUE=PT-D610BT\nPTOUCH_ALLOWED_UIDS={uid}\n")

    def start(self):
        self.sock = os.path.join(self.dir, "helper.sock")
        env = dict(os.environ, PATH=self.fake + ":/usr/bin:/bin", FAKE=self.dir, PTOUCH_HELPER_ETC=self.etc,
                   PTOUCH_HELPER_PAUSE_SCALE="0.02")
        self.proc = subprocess.Popen([sys.executable, HELPER, self.sock], env=env, stderr=subprocess.PIPE, text=True)
        for _ in range(100):
            if os.path.exists(self.sock):
                return
            time.sleep(0.05)
        self.fail("helper did not start: " + self.proc.stderr.read())

    def tearDown(self):
        self.proc.kill()
        self.proc.wait()
        self.proc.stderr.close()
        shutil.rmtree(self.dir)

    def ask(self, request):
        raw = request if isinstance(request, bytes) else (json.dumps(request) + "\n").encode()
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
            s.connect(self.sock)
            s.sendall(raw)
            data = b""
            while not data.endswith(b"\n"):
                chunk = s.recv(65536)
                if not chunk:
                    break
                data += chunk
        return json.loads(data)

    def log(self, name):
        path = os.path.join(self.dir, name)
        if not os.path.exists(path):
            return ""
        with open(path) as f:
            return f.read()

    # -- validation -----------------------------------------------------------------

    def test_rejects_malformed_requests(self):
        cases = [b"not json\n", b"[1,2]\n", {"op": "shell"}, {"op": "status", "extra": 1},
                 {"op": "scan", "seconds": 0}, {"op": "scan", "seconds": 21}, {"op": "scan", "seconds": True},
                 {"op": "scan", "seconds": "5"}, {"op": "scan", "mac": PRINTER},
                 {"op": "setup", "mac": PRINTER, "channel": 31}, {"op": "setup", "mac": PRINTER, "channel": -1}]
        for request in cases:
            with self.subTest(request=request):
                self.assertFalse(self.ask(request)["ok"])
        self.assertEqual("", self.log("bluetoothctl.log"))

    def test_rejects_anything_but_a_plain_mac(self):
        for mac in ["AA:BB:CC:DD:EE", "AA:BB:CC:DD:EE:0G", "AA-BB-CC-DD-EE-01", f"{PRINTER}\nremove {PHONE}",
                    f"{PRINTER} ", f"{PRINTER};x", "", None, 7, ["AA"]]:
            for op in ("pair", "setup", "forget"):
                with self.subTest(mac=mac, op=op):
                    reply = self.ask({"op": op, "mac": mac})
                    self.assertFalse(reply["ok"])
                    self.assertIn("mac must look like", reply["error"])
        self.assertEqual("", self.log("bluetoothctl.log"))

    def test_rejects_an_overlong_request(self):
        self.assertEqual("request too long", self.ask(b"{" + b" " * 5000 + b"}\n")["error"])

    def test_refuses_a_caller_that_is_not_allowed(self):
        self.tearDown()
        self.setUp_with_uid(os.getuid() + 12345)
        self.assertEqual({"ok": False, "error": "not allowed"}, self.ask({"op": "status"}))

    def setUp_with_uid(self, uid):
        self.dir = tempfile.mkdtemp(prefix="ptouch-helper-")
        self.fake = os.path.join(self.dir, "bin")
        self.etc = os.path.join(self.dir, "etc")
        os.makedirs(self.fake)
        os.makedirs(self.etc)
        for name, body in FAKES.items():
            path = os.path.join(self.fake, name)
            with open(path, "w") as f:
                f.write(body)
            os.chmod(path, 0o755)
        self.write_config(uid)
        self.start()

    # -- the flow -------------------------------------------------------------------

    def test_scan_lists_only_matching_printers_on_the_configured_adapter(self):
        reply = self.ask({"op": "scan", "seconds": 1})
        self.assertEqual([{"mac": PRINTER, "name": "PT-D610BT4521"}], reply["devices"])
        self.assertEqual(f"select {ADAPTER}", self.log("bluetoothctl.log").splitlines()[0])

    def test_pair_needs_a_recent_scan_and_a_matching_name(self):
        self.assertIn("scan first", self.ask({"op": "pair", "mac": PRINTER})["error"])
        self.ask({"op": "scan", "seconds": 1})
        self.assertIn("scan first", self.ask({"op": "pair", "mac": PHONE})["error"])
        reply = self.ask({"op": "pair", "mac": PRINTER.lower()})
        self.assertEqual((True, True, True), (reply["ok"], reply["paired"], reply["trusted"]))
        session = self.log("bluetoothctl.log").splitlines()
        self.assertIn(f"pair {PRINTER}", session)
        self.assertIn(f"trust {PRINTER}", session)
        self.assertNotIn(PHONE, self.log("bluetoothctl.log").replace(f"Device {PHONE}", ""))

    def test_setup_binds_the_port_on_the_adapter_and_creates_the_queue(self):
        self.assertIn("pair the printer first", self.ask({"op": "setup", "mac": PRINTER})["error"])
        self.ask({"op": "scan", "seconds": 1})
        self.ask({"op": "pair", "mac": PRINTER})
        reply = self.ask({"op": "setup", "mac": PRINTER})
        self.assertTrue(reply["ok"], reply)
        self.assertEqual((1, "/dev/rfcomm0", "PT-D610BT"), (reply["channel"], reply["device"], reply["queue"]))
        with open(os.path.join(self.etc, "rfcomm.env")) as f:
            env = f.read()
        for line in [f"PTOUCH_MAC={PRINTER}", "PTOUCH_ADAPTER=hci1", "PTOUCH_RFCOMM_INDEX=0", "PTOUCH_CHANNEL=1"]:
            self.assertIn(line, env)
        commands = self.log("commands.log")
        self.assertIn(f"sdptool -i hci1 search --bdaddr {PRINTER} SP", commands)
        self.assertIn("systemctl restart ptouch-rfcomm.service", commands)
        # The sandboxed helper cannot enable units; the host enables it once.
        self.assertNotIn("systemctl enable", commands)
        self.assertFalse(any("warning" in s for s in reply["steps"]))
        self.assertIn("-o pdftops-renderer-default=gs", commands)
        self.assertIn("lpadmin -p PT-D610BT -E -v rfcomm:/dev/rfcomm0 -m "
                      "ptouch-driver/Brother-PT-D610BT-ptouch-pt.ppd", commands)
        status = self.ask({"op": "status"})
        self.assertEqual(PRINTER, status["device"]["mac"])
        self.assertTrue(status["device"]["paired"] and status["queue"]["present"] and status["rfcomm"]["service_active"])

    def test_setup_without_a_driver_keeps_the_port_and_says_so(self):
        open(os.path.join(self.dir, "no-driver"), "w").close()
        self.ask({"op": "scan", "seconds": 1})
        self.ask({"op": "pair", "mac": PRINTER})
        reply = self.ask({"op": "setup", "mac": PRINTER})
        self.assertFalse(reply["ok"])
        self.assertIn("no P-touch driver", reply["error"])
        self.assertIn("bound /dev/rfcomm0", reply["steps"])
        self.assertNotIn("lpadmin", self.log("commands.log"))

    def test_setup_does_not_guess_a_channel(self):
        open(os.path.join(self.dir, "no-sdp"), "w").close()
        self.ask({"op": "scan", "seconds": 1})
        self.ask({"op": "pair", "mac": PRINTER})
        self.assertIn("serial port", self.ask({"op": "setup", "mac": PRINTER})["error"])
        self.assertFalse(os.path.exists(os.path.join(self.etc, "rfcomm.env")))
        self.assertTrue(self.ask({"op": "setup", "mac": PRINTER, "channel": 2})["ok"])

    def test_setup_warns_when_the_host_did_not_enable_the_port_unit(self):
        open(os.path.join(self.dir, "unit-disabled"), "w").close()
        self.ask({"op": "scan", "seconds": 1})
        self.ask({"op": "pair", "mac": PRINTER})
        reply = self.ask({"op": "setup", "mac": PRINTER})
        self.assertTrue(reply["ok"])
        self.assertTrue(any("not enabled" in s for s in reply["steps"]))
        self.assertFalse(self.ask({"op": "status"})["rfcomm"]["service_enabled"])

    def test_forget_undoes_setup_and_pairing(self):
        self.ask({"op": "scan", "seconds": 1})
        self.ask({"op": "pair", "mac": PRINTER})
        self.ask({"op": "setup", "mac": PRINTER})
        reply = self.ask({"op": "forget", "mac": PRINTER})
        self.assertTrue(reply["ok"])
        self.assertFalse(os.path.exists(os.path.join(self.etc, "rfcomm.env")))
        self.assertIn("lpadmin -x PT-D610BT", self.log("commands.log"))
        self.assertIn(f"remove {PRINTER}", self.log("bluetoothctl.log"))
        self.assertIn("systemctl stop ptouch-rfcomm.service", self.log("commands.log"))
        self.assertNotIn("systemctl disable", self.log("commands.log"))
        self.assertIn("scan first", self.ask({"op": "pair", "mac": PRINTER})["error"])


if __name__ == "__main__":
    unittest.main(verbosity=1)
