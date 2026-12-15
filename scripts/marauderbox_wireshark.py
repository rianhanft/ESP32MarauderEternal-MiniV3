#!/usr/bin/env python3
"""MarauderBox -> Wireshark live USB pcap bridge.

MarauderBox streams captured 802.11 frames out its USB serial port as a pcap
byte stream wrapped in [BUF/BEGIN] ... [BUF/CLOSE] markers (so ordinary console
text on the same port is ignored). This script pulls those chunks off the
serial port, strips the markers, and emits a clean pcap stream (link type 105,
LINKTYPE_IEEE802_11) that Wireshark can read live.

On the device: WiFi > Sniffers > Raw Sniff > "Stream to USB (all)"
(optionally pick networks first with Select Network / Select by SSID).

Two ways to use it
------------------
1) Wireshark extcap (one click). Copy this file into Wireshark's extcap
   folder and make it executable:
     - Linux/macOS: ~/.config/wireshark/extcap/  (or Help > About > Folders)
         chmod +x marauderbox_wireshark.py
     - Windows:     %APPDATA%\\Wireshark\\extcap\\   (also copy a .bat that runs
                    "python marauderbox_wireshark.py %*" if .py isn't launched)
   Re-open Wireshark; "MarauderBox USB" appears in the interface list. Click
   the gear, set the serial port, and start.

2) Plain pipe (no install). Stream straight into Wireshark:
     Linux/macOS:
       python3 marauderbox_wireshark.py --port /dev/ttyACM0 | wireshark -k -i -
     Windows (PowerShell):
       python marauderbox_wireshark.py --port COM5 | wireshark -k -i -
   ...or save to a file and open it later:
       python3 marauderbox_wireshark.py --port /dev/ttyACM0 --out capture.pcap

Requires: pyserial  ->  pip install pyserial

Note: the device shares its USB serial with its console/CLI. Close any other
program holding the port (the web flasher, Arduino Serial Monitor, another
Wireshark) before starting, or nothing will come through. On native-USB boards
the baud rate is nominal and ignored by the hardware.
"""

import argparse
import struct
import sys
import time

BEGIN = b"[BUF/BEGIN]"
CLOSE = b"[BUF/CLOSE]"
DLT_IEEE802_11 = 105  # must match PcapHeader.cpp (writeLittleEndian32(105,...))
# On-the-wire bytes of the little-endian pcap magic 0xa1b2c3d4 (how both this
# script and the firmware's writeLittleEndian32() lay it down).
PCAP_MAGIC = b"\xd4\xc3\xb2\xa1"
PCAP_GLOBAL_HEADER_SIZE = 24


def make_global_header(snaplen=65535, linktype=DLT_IEEE802_11):
    """A standard little-endian pcap global header (magic a1b2c3d4, v2.4)."""
    return struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, snaplen, linktype)


class HeaderStripper:
    """Wraps the output stream and drops the device's OWN pcap global header if
    we happen to catch it, so it is never duplicated. We always write a fresh
    header ourselves (see pump), which is what makes the stream valid even when
    this script starts mid-capture -- the exact case that yields Wireshark's
    'magic = 0x0000026d' error (that value is a packet timestamp, not a header).
    """

    def __init__(self, out):
        self.out = out
        self.decided = False
        self.pending = bytearray()

    def write(self, data):
        if self.decided:
            self.out.write(data)
            return
        self.pending += data
        if len(self.pending) < PCAP_GLOBAL_HEADER_SIZE:
            return  # wait until we can tell whether a header is at the front
        buf = bytes(self.pending)
        self.pending = bytearray()
        self.decided = True
        if buf[:4] == PCAP_MAGIC:
            buf = buf[PCAP_GLOBAL_HEADER_SIZE:]  # drop the device's header
        if buf:
            self.out.write(buf)

    def flush(self):
        self.out.flush()

    def close_emit(self):
        # Stream ended before we accumulated a full header's worth of bytes:
        # emit whatever we have (minus a header if one is present and complete).
        if not self.decided and self.pending:
            buf = bytes(self.pending)
            self.pending = bytearray()
            self.decided = True
            if len(buf) >= PCAP_GLOBAL_HEADER_SIZE and buf[:4] == PCAP_MAGIC:
                buf = buf[PCAP_GLOBAL_HEADER_SIZE:]
            if buf:
                self.out.write(buf)
        self.out.flush()


def _fail(msg):
    sys.stderr.write("marauderbox_wireshark: " + msg + "\n")
    sys.exit(1)


def open_serial(port, baud):
    try:
        import serial  # pyserial
    except ImportError:
        _fail("pyserial is not installed. Run: pip install pyserial")
    try:
        # Short read timeout so the extraction loop stays responsive and we can
        # flush partial chunks to Wireshark promptly.
        return serial.Serial(port, baud, timeout=0.1)
    except Exception as exc:  # noqa: BLE001 - surface the real reason to the user
        _fail("could not open serial port %r: %s" % (port, exc))


def pump(ser, out):
    """Read marker-delimited pcap chunks from `ser`, write clean pcap to `out`.

    Handles markers that straddle a read boundary by retaining a short tail.
    Everything outside a [BUF/BEGIN]..[BUF/CLOSE] pair (console/CLI text) is
    discarded. `out` must be a binary, flushable stream.
    """
    # Always start the output with our own valid pcap global header, so the
    # stream is well-formed no matter when this script attaches relative to the
    # device's capture. The device's own header (if we catch it) is dropped by
    # the HeaderStripper so it is never duplicated.
    out.write(make_global_header())
    out.flush()
    sink = HeaderStripper(out)

    buf = bytearray()
    in_chunk = False
    try:
        while True:
            data = ser.read(4096)
            if data:
                buf += data
            else:
                # idle tick; keep looping (serial timeout expired with no bytes)
                pass

            while True:
                if not in_chunk:
                    i = buf.find(BEGIN)
                    if i < 0:
                        # no opener yet; keep only a possible partial-marker tail
                        if len(buf) > len(BEGIN) - 1:
                            del buf[: len(buf) - (len(BEGIN) - 1)]
                        break
                    del buf[: i + len(BEGIN)]
                    in_chunk = True
                else:
                    j = buf.find(CLOSE)
                    if j < 0:
                        # emit everything except a possible partial close marker
                        keep = len(CLOSE) - 1
                        if len(buf) > keep:
                            sink.write(bytes(buf[: len(buf) - keep]))
                            sink.flush()
                            del buf[: len(buf) - keep]
                        break
                    sink.write(bytes(buf[:j]))
                    sink.flush()
                    del buf[: j + len(CLOSE)]
                    in_chunk = False
    except (BrokenPipeError, KeyboardInterrupt):
        pass
    except Exception as exc:  # noqa: BLE001
        sys.stderr.write("marauderbox_wireshark: stream ended: %s\n" % exc)
    finally:
        try:
            sink.close_emit()
        except Exception:  # noqa: BLE001
            pass


# ---- extcap protocol ------------------------------------------------------

def extcap_interfaces():
    print("extcap {version=1.0}{display=MarauderBox}"
          "{help=https://github.com/rianhanft/ESP32MarauderEternal-MiniV3}")
    print("interface {value=marauderbox}{display=MarauderBox USB (Wireshark stream)}")


def extcap_dlts():
    print("dlt {number=%d}{name=IEEE802_11}{display=IEEE 802.11}" % DLT_IEEE802_11)


def extcap_config():
    print("arg {number=0}{call=--port}{display=Serial port}{type=string}"
          "{required=true}{tooltip=e.g. /dev/ttyACM0, /dev/ttyUSB0 or COM5}")
    print("arg {number=1}{call=--baud}{display=Baud rate}{type=integer}"
          "{default=115200}{tooltip=Ignored on native-USB boards}")


def extcap_capture(port, baud, fifo):
    ser = open_serial(port, baud)
    # Wireshark created the fifo/named pipe; open it for binary writing.
    try:
        out = open(fifo, "wb")
    except Exception as exc:  # noqa: BLE001
        _fail("could not open capture fifo %r: %s" % (fifo, exc))
    # Give the device a moment after the port opens (some boards reset on DTR).
    time.sleep(0.2)
    with out:
        pump(ser, out)


def main():
    p = argparse.ArgumentParser(add_help=True, description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", help="serial port (e.g. /dev/ttyACM0 or COM5)")
    p.add_argument("--baud", type=int, default=115200,
                   help="baud rate (default 115200; ignored on native USB)")
    p.add_argument("--out", default="-",
                   help="output pcap path, or '-' for stdout (default)")

    # extcap entry points (passed by Wireshark). Parsed leniently so unknown
    # extcap args from different Wireshark versions do not abort the call.
    p.add_argument("--extcap-interfaces", action="store_true")
    p.add_argument("--extcap-dlts", action="store_true")
    p.add_argument("--extcap-config", action="store_true")
    p.add_argument("--capture", action="store_true")
    p.add_argument("--extcap-interface")
    p.add_argument("--extcap-version")
    p.add_argument("--fifo")
    args, _unknown = p.parse_known_args()

    if args.extcap_interfaces:
        extcap_interfaces()
        return
    if args.extcap_dlts:
        extcap_dlts()
        return
    if args.extcap_config:
        extcap_config()
        return
    if args.capture:
        if not args.fifo or not args.port:
            _fail("--capture requires --fifo (from Wireshark) and --port")
        extcap_capture(args.port, args.baud, args.fifo)
        return

    # Standalone / pipe mode.
    if not args.port:
        _fail("no --port given. Example: --port /dev/ttyACM0 | wireshark -k -i -")
    ser = open_serial(args.port, args.baud)
    if args.out == "-":
        out = sys.stdout.buffer
    else:
        out = open(args.out, "wb")
    with ser:
        pump(ser, out)
    if args.out != "-":
        out.close()


if __name__ == "__main__":
    main()
