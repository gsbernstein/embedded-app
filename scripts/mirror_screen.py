#!/usr/bin/env python3
"""Mirror the Sol Reader's e-ink framebuffer to a computer over USB.

The firmware exposes a MIRROR DirectCommand on the device's USB command port:
sending "MIRROR 1" makes every screen update stream the full 1bpp framebuffer
out as a "FRAME <size>" line followed by <size> raw bytes and a newline. This
script finds the command port (via the same CONNECT handshake the web app
uses), enables mirroring, and renders frames either live (tkinter window) or
to PNG files.

Frame format: CONFIG_DISPLAY_WIDTH x CONFIG_DISPLAY_HEIGHT (256x256 on the
glasses), 1bpp, MSB-first, row-major. Bit polarity matches the device's own
screenshot pipeline: bit=1 renders white, bit=0 renders black. Use --invert
if that looks wrong on your firmware.

Requirements: pyserial. Two easy ways to run:

  # ESP-IDF environment (already has pyserial); headless PNG saving:
  . ~/esp/esp-idf/export.sh && python3 scripts/mirror_screen.py --save-dir /tmp/shots

  # System python with pyserial installed; gets the live tkinter preview:
  python3 -m pip install --user pyserial && /usr/bin/python3 scripts/mirror_screen.py

The live preview needs both tkinter and PIL; without them the script runs
headless and saves PNGs (a pure-python encoder is used when PIL is missing).

Note: while mirroring is enabled the firmware streams 8 KiB per screen update,
which adds overhead to UI rendering. The script sends "MIRROR 0" on exit.
"""

import argparse
import os
import struct
import sys
import time
import zlib

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    print(
        "pyserial is required. Run inside the ESP-IDF environment:\n"
        "  . ~/esp/esp-idf/export.sh && python3 scripts/mirror_screen.py\n"
        "or install it for system python:\n"
        "  python3 -m pip install --user pyserial",
        file=sys.stderr,
    )
    sys.exit(1)

try:
    from PIL import Image, ImageTk

    HAVE_PIL = True
except ImportError:
    HAVE_PIL = False

try:
    import tkinter as tk

    HAVE_TK = True
except ImportError:
    HAVE_TK = False

VID_ESPRESSIF = 0x303A
BAUD = 115200
CONNECT_TIMEOUT_S = 1.0


def png_encode(gray, width, height):
    """Encode 8-bit grayscale bytes as a PNG using only zlib (no PIL)."""
    raw = bytearray()
    for y in range(height):
        raw.append(0)  # filter: none
        raw += gray[y * width : (y + 1) * width]

    def chunk(tag, data):
        payload = tag + data
        length = struct.pack(">I", len(data))
        crc = struct.pack(">I", zlib.crc32(payload) & 0xFFFFFFFF)
        return length + payload + crc

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )


def build_expand_table(white, black):
    """Lookup table mapping each framebuffer byte to its 8 grayscale pixels."""
    table = []
    for value in range(256):
        table.append(
            bytes(white if (value >> (7 - bit)) & 1 else black for bit in range(8))
        )
    return table


class FrameStream:
    """Parses the device command port: text lines plus FRAME blocks.

    feed() takes raw bytes and appends ("line", str) or ("frame", bytes)
    events to `out`. The binary payload follows its "FRAME <n>" line
    immediately and may itself contain newline bytes, so the payload length
    is counted rather than scanned for.
    """

    def __init__(self):
        self._buf = bytearray()
        self._payload_remaining = 0

    def feed(self, data, out):
        self._buf += data
        while True:
            if self._payload_remaining > 0:
                if len(self._buf) < self._payload_remaining:
                    return
                out.append(("frame", bytes(self._buf[: self._payload_remaining])))
                del self._buf[: self._payload_remaining]
                self._payload_remaining = 0
                # consume the trailing newline the firmware appends
                if self._buf and self._buf[0] == 0x0A:
                    del self._buf[0]
                continue
            idx = self._buf.find(b"\n")
            if idx == -1:
                return
            line = bytes(self._buf[:idx]).rstrip(b"\r")
            del self._buf[: idx + 1]
            text = line.decode("utf-8", "replace")
            out.append(("line", text))
            if text.startswith("FRAME "):
                try:
                    self._payload_remaining = int(text.split()[1])
                except (IndexError, ValueError):
                    self._payload_remaining = 0


def find_command_port(explicit=None):
    """Locate the DirectCommand port by probing the CONNECT handshake."""
    if explicit:
        candidates = [explicit]
    else:
        candidates = [
            p.device
            for p in list_ports.comports()
            if p.vid == VID_ESPRESSIF
            or "sol reader" in (p.description or "").lower()
        ]
    for dev in candidates:
        try:
            ser = serial.Serial()
            ser.port = dev
            ser.baudrate = BAUD
            ser.timeout = 0.1
            ser.dtr = False
            ser.rts = False
            ser.open()
        except (serial.SerialException, OSError):
            continue
        try:
            ser.write(b"CONNECT\n")
            ser.flush()
            deadline = time.time() + CONNECT_TIMEOUT_S
            buf = bytearray()
            while time.time() < deadline:
                chunk = ser.read(256)
                if chunk:
                    buf += chunk
                    if b"CONNECT" in buf:
                        return dev
        except (serial.SerialException, OSError):
            pass
        finally:
            try:
                ser.close()
            except OSError:
                pass
    return None


class MirrorSession:
    def __init__(self, args):
        self.args = args
        self.stop = False
        self.frames = 0
        self.bytes_rx = 0
        self.stream = FrameStream()
        self.latest_gray = None
        self.table = build_expand_table(
            white=255 if not args.invert else 0,
            black=0 if not args.invert else 255,
        )
        if args.save_dir:
            os.makedirs(args.save_dir, exist_ok=True)
        self.ser = None

    def open(self, port):
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = BAUD
        self.ser.timeout = 0.2
        self.ser.dtr = False
        self.ser.rts = False
        self.ser.open()
        self.ser.write(b"MIRROR 1\n")
        self.ser.flush()

    def close(self):
        if self.ser is not None:
            try:
                self.ser.write(b"MIRROR 0\n")
                self.ser.flush()
                time.sleep(0.05)
                self.ser.close()
            except OSError:
                pass
            self.ser = None

    def drain(self):
        """Read whatever is available; returns False if the port died."""
        try:
            data = self.ser.read(65536)
        except (serial.SerialException, OSError) as exc:
            print(f"[usb] read failed: {exc}", file=sys.stderr)
            return False
        if not data:
            return True
        out = []
        self.stream.feed(data, out)
        for kind, payload in out:
            if kind == "line":
                self.handle_line(payload)
            else:
                self.handle_frame(payload)
        return True

    def handle_line(self, line):
        if self.args.verbose or line.startswith("MIRROR"):
            print(f"[device] {line}")

    def handle_frame(self, frame):
        expected = (self.args.width * self.args.height + 7) // 8
        if len(frame) != expected:
            print(f"[frame] got {len(frame)} bytes, expected {expected}", file=sys.stderr)
            return
        self.frames += 1
        self.bytes_rx += len(frame)
        gray = b"".join(self.table[byte] for byte in frame)
        if self.args.save_dir:
            path = os.path.join(
                self.args.save_dir,
                "frame-{:06d}-{}.png".format(self.frames, int(time.time())),
            )
            with open(path, "wb") as fh:
                if HAVE_PIL:
                    Image.frombytes("L", (self.args.width, self.args.height), gray).save(path)
                else:
                    fh.write(png_encode(gray, self.args.width, self.args.height))
        self.latest_gray = gray


def run_headless(session):
    print(f"Headless mode: frames saved to {session.args.save_dir or '(none)'}")
    print("Press Ctrl+C to stop.")
    while not session.stop:
        if not session.drain():
            break
        if session.frames and session.frames % 100 == 0:
            print(f"[stats] {session.frames} frames, {session.bytes_rx / 1e6:.1f} MB")


def run_live(session):
    root = tk.Tk()
    root.title("Sol Reader mirror")
    canvas = tk.Canvas(
        root, width=session.args.width, height=session.args.height, bg="gray70"
    )
    canvas.pack()
    image_id = canvas.create_image(0, 0, anchor="nw")
    photo = None

    def pump():
        nonlocal photo
        if session.drain():
            pass
        else:
            session.stop = True
        if session.latest_gray is not None:
            img = Image.frombytes(
                "L", (session.args.width, session.args.height), session.latest_gray
            )
            session.latest_gray = None
            photo = ImageTk.PhotoImage(img)
            canvas.itemconfig(image_id, image=photo)
            canvas.image = photo  # keep a reference alive
            root.title(
                f"Sol Reader mirror — {session.frames} frames, "
                f"{session.bytes_rx // 1024} KiB"
            )
        if session.stop:
            root.destroy()
            return
        root.after(30, pump)

    root.after(100, pump)
    root.protocol("WM_DELETE_WINDOW", lambda: setattr(session, "stop", True))
    root.mainloop()


def main():
    ap = argparse.ArgumentParser(description="Mirror the Sol Reader screen over USB.")
    ap.add_argument("--port", help="serial device path (default: auto-discover)")
    ap.add_argument("--width", type=int, default=256)
    ap.add_argument("--height", type=int, default=256)
    ap.add_argument("--invert", action="store_true", help="flip pixel polarity")
    ap.add_argument("--save-dir", help="write each frame as a PNG here")
    ap.add_argument("--no-live", action="store_true", help="disable the tkinter preview")
    ap.add_argument("--verbose", action="store_true", help="print all device lines")
    args = ap.parse_args()

    live = HAVE_PIL and HAVE_TK and not args.no_live
    if not live and args.save_dir is None:
        args.save_dir = "mirror-frames"
        if not HAVE_PIL or not HAVE_TK:
            print(
                "Note: live preview needs tkinter+PIL; saving PNGs to mirror-frames/ instead."
            )

    print("Looking for the Sol Reader command port...")
    port = find_command_port(args.port)
    if port is None:
        print(
            "No Sol Reader command port found. Is the device connected and awake?",
            file=sys.stderr,
        )
        return 1
    print(f"Using port {port}; expecting {args.width}x{args.height} @1bpp frames")

    session = MirrorSession(args)
    try:
        session.open(port)
    except (serial.SerialException, OSError) as exc:
        print(f"Failed to open {port}: {exc}", file=sys.stderr)
        return 1

    print("Mirroring. Press Ctrl+C (or close the window) to stop.")
    try:
        if live:
            run_live(session)
        else:
            run_headless(session)
    except KeyboardInterrupt:
        pass
    finally:
        session.close()
        print(f"Done: {session.frames} frames, {session.bytes_rx / 1e6:.1f} MB")
    return 0


if __name__ == "__main__":
    sys.exit(main())