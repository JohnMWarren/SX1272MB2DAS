"""
LoRa-термінал для Nucleo-L073RZ + SX1272MB2xAS.
Залежність:  pip install pyserial
Запуск:      python lora_terminal.py

Протокол з платою (115200 8N1, рядки закінчуються '\n', STX = 0x02):
  ПК -> плата:  STX"GET"  |  STX"SET F=.. BW=.. SF=.. CR=.. PWR=.. PRE=.. SYNC=.. CRC=.."  |  текст чату
  плата -> ПК:  STX"CFG ..."  |  STX"OK"  |  STX"RX <rssi> <snr> <текст>"  |  STX"ERR <код>"
"""
import queue
import threading
import tkinter as tk
from datetime import datetime
from tkinter import ttk, messagebox

import serial
from serial.tools import list_ports

try:
    import winsound
except ImportError:          # не Windows
    winsound = None

BAUD = 115200
STX = b"\x02"
MAX_MSG_BYTES = 190          # LINE_MAX у прошивці = 200

# ---------- параметри LoRa: (ключ, підпис, значення списку, редагований) ----------
BW_MAP = {"125": 0, "250": 1, "500": 2}
CR_MAP = {"4/5": 1, "4/6": 2, "4/7": 3, "4/8": 4}
CRC_MAP = {"ON": 1, "OFF": 0}


def freq_values():
    eu = [f"{863.0 + i * 0.1:.3f}" for i in range(71)]       # 863.0 .. 870.0
    us = [f"{902.0 + i * 0.2:.3f}" for i in range(131)]      # 902.0 .. 928.0
    return eu + us


PARAMS = [
    ("freq", "Frequency, MHz", freq_values(), True, "868.100"),
    ("bw",   "Bandwidth, kHz", list(BW_MAP), False, "125"),
    ("sf",   "Spreading factor", [str(i) for i in range(7, 13)], False, "7"),
    ("cr",   "Coding rate", list(CR_MAP), False, "4/5"),
    ("pwr",  "TX power, dBm", [str(i) for i in range(-1, 15)], False, "14"),
    ("pre",  "Preamble, symbols", ["6", "8", "10", "12", "16", "32", "64"], True, "8"),
    ("sync", "Sync word", ["0x12", "0x34"], True, "0x12"),
    ("crc",  "Payload CRC", list(CRC_MAP), False, "ON"),
]


class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("LoRa SX1272 terminal")
        self.geometry("920x720")
        self.minsize(820, 600)

        self.ser = None
        self.reader = None
        self.stop_evt = threading.Event()
        self.q = queue.Queue()
        self.connected = False
        self.cfg_received = False
        self.port_map = {}
        self.combos = {}

        self.columnconfigure(0, weight=1)
        self.rowconfigure(2, weight=1)
        self._build_port_frame()
        self._build_lora_frame()
        self._build_chat_frame()

        self.scan_ports()
        self._set_connected(False)
        self.after(50, self._poll_queue)
        self.protocol("WM_DELETE_WINDOW", self._on_close)

    # ------------------------------------------------------------------ UI
    def _build_port_frame(self):
        f = ttk.LabelFrame(self, text=" COM port ")
        f.grid(row=0, column=0, sticky="ew", padx=8, pady=(8, 4))
        f.columnconfigure(0, weight=1)

        self.port_cb = ttk.Combobox(f, state="readonly")
        self.port_cb.grid(row=0, column=0, sticky="ew", padx=6, pady=8)
        ttk.Button(f, text="Scan", command=self.scan_ports).grid(row=0, column=1, padx=4)
        self.conn_btn = ttk.Button(f, text="Connect", command=self.toggle_connect)
        self.conn_btn.grid(row=0, column=2, padx=4)
        self.status_lbl = tk.Label(f, text="Not connected", fg="#c0392b",
                                   font=("Segoe UI", 10, "bold"), width=16, anchor="w")
        self.status_lbl.grid(row=0, column=3, padx=(8, 10))

    def _build_lora_frame(self):
        f = ttk.LabelFrame(self, text=" LoRa SX1272 settings ")
        f.grid(row=1, column=0, sticky="ew", padx=8, pady=4)
        for i in range(len(PARAMS)):
            f.columnconfigure(i, weight=1, uniform="p")

        for i, (key, caption, values, editable, default) in enumerate(PARAMS):
            cb = ttk.Combobox(f, values=values, width=10,
                              state="normal" if editable else "readonly")
            cb.set(default)
            cb.grid(row=0, column=i, padx=6, pady=(10, 0), sticky="ew")
            cb.bind("<<ComboboxSelected>>", lambda e: self._update_info())
            cb.bind("<KeyRelease>", lambda e: self._update_info())
            ttk.Label(f, text=caption, font=("Segoe UI", 8)).grid(row=1, column=i, pady=(0, 6))
            self.combos[key] = cb

        bar = ttk.Frame(f)
        bar.grid(row=2, column=0, columnspan=len(PARAMS), sticky="ew", padx=6, pady=(0, 8))
        bar.columnconfigure(2, weight=1)
        self.read_btn = ttk.Button(bar, text="Read", command=self.read_settings)
        self.read_btn.grid(row=0, column=0, padx=(0, 6))
        self.write_btn = ttk.Button(bar, text="Write", command=self.write_settings)
        self.write_btn.grid(row=0, column=1, padx=(0, 10))
        self.lora_msg = ttk.Label(bar, text="")
        self.lora_msg.grid(row=0, column=2, sticky="w")
        self.info_lbl = ttk.Label(bar, text="", foreground="#555")
        self.info_lbl.grid(row=0, column=3, sticky="e")
        self._update_info()

    def _build_chat_frame(self):
        f = ttk.LabelFrame(self, text=" Chat ")
        f.grid(row=2, column=0, sticky="nsew", padx=8, pady=(4, 8))
        f.columnconfigure(0, weight=1)
        f.rowconfigure(0, weight=1)

        self.chat = tk.Text(f, height=10, wrap="word", state="disabled",
                            font=("Consolas", 10), bg="#fbfbfb")
        sb = ttk.Scrollbar(f, command=self.chat.yview)
        self.chat.configure(yscrollcommand=sb.set)
        self.chat.grid(row=0, column=0, columnspan=2, sticky="nsew", padx=(6, 0), pady=6)
        sb.grid(row=0, column=2, sticky="ns", pady=6, padx=(0, 6))
        self.chat.tag_configure("tx", foreground="#1f5fbf")
        self.chat.tag_configure("rx", foreground="#1e8449")
        self.chat.tag_configure("sys", foreground="#888888")
        self.chat.tag_configure("err", foreground="#c0392b")

        self.msg_var = tk.StringVar()
        self.entry = ttk.Entry(f, textvariable=self.msg_var)
        self.entry.grid(row=1, column=0, sticky="ew", padx=(6, 4), pady=(0, 8))
        self.entry.bind("<Return>", lambda e: self.send_message())
        self.send_btn = ttk.Button(f, text="Send", command=self.send_message)
        self.send_btn.grid(row=1, column=1, columnspan=2, padx=(0, 6), pady=(0, 8))

    # ------------------------------------------------------------- helpers
    def _set_connected(self, state):
        self.connected = state
        if state:
            self.status_lbl.config(text="Connected", fg="#1e8449")
            self.conn_btn.config(text="Disconnect")
        else:
            self.status_lbl.config(text="Not connected", fg="#c0392b")
            self.conn_btn.config(text="Connect")
        st = "normal" if state else "disabled"
        for b in (self.read_btn, self.write_btn, self.send_btn):
            b.config(state=st)
        self.entry.config(state=st)

    def log(self, text, tag="sys"):
        """Нові повідомлення зверху."""
        ts = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
        self.chat.config(state="normal")
        self.chat.insert("1.0", f"{ts}  {text}\n", tag)
        self.chat.config(state="disabled")

    def beep(self):
        if winsound:
            threading.Thread(target=winsound.Beep, args=(1200, 120), daemon=True).start()
        else:
            self.bell()

    def _update_info(self):
        try:
            bw = int(self.combos["bw"].get()) * 1000
            sf = int(self.combos["sf"].get())
            cr = CR_MAP[self.combos["cr"].get()]
            bps = sf * bw * 4 / ((4 + cr) * 2 ** sf)
            self.info_lbl.config(text=f"≈ {bps:.0f} bit/s")
        except (ValueError, KeyError):
            self.info_lbl.config(text="")

    # ----------------------------------------------------------- COM port
    def scan_ports(self):
        self.port_map = {}
        items = []
        preferred = None
        for p in sorted(list_ports.comports(), key=lambda x: x.device):
            label = f"{p.device} — {p.description}"
            self.port_map[label] = p.device
            items.append(label)
            if preferred is None and any(k in (p.description or "").lower()
                                         for k in ("stlink", "st-link", "stmicro")):
                preferred = label
        self.port_cb["values"] = items
        if items:
            self.port_cb.set(preferred or items[0])
        else:
            self.port_cb.set("")

    def toggle_connect(self):
        if self.connected:
            self.disconnect()
        else:
            self.connect()

    def connect(self):
        device = self.port_map.get(self.port_cb.get())
        if not device:
            messagebox.showwarning("COM port", "Select a COM port first (Scan).")
            return
        try:
            self.ser = serial.Serial(device, BAUD, timeout=0.1, write_timeout=1)
        except (serial.SerialException, OSError) as e:
            messagebox.showerror("COM port", f"Cannot open {device}:\n{e}")
            return
        self.stop_evt.clear()
        self.reader = threading.Thread(target=self._reader_loop, args=(self.ser,), daemon=True)
        self.reader.start()
        self.cfg_received = False
        self._set_connected(True)
        self.log(f"Connected to {device}")
        self._request_cfg(0)               # налаштування читаються при першому підключенні

    def disconnect(self):
        self.stop_evt.set()
        if self.reader:
            self.reader.join(timeout=1)
        if self.ser:
            try:
                self.ser.close()
            except Exception:
                pass
        self.ser = None
        self.reader = None
        self._set_connected(False)
        self.lora_msg.config(text="")
        self.log("Disconnected")

    def _reader_loop(self, ser):
        buf = bytearray()
        while not self.stop_evt.is_set():
            try:
                data = ser.read(ser.in_waiting or 1)
            except (serial.SerialException, OSError):
                self.q.put(("lost", b""))
                return
            if not data:
                continue
            buf += data
            while b"\n" in buf:
                line, _, rest = bytes(buf).partition(b"\n")
                buf = bytearray(rest)
                self.q.put(("line", line))

    def _send_raw(self, data: bytes):
        if not (self.ser and self.connected):
            return False
        try:
            self.ser.write(data)
            return True
        except (serial.SerialException, OSError):
            self.q.put(("lost", b""))
            return False

    def _send_cmd(self, text):
        return self._send_raw(STX + text.encode("ascii") + b"\n")

    # ------------------------------------------------------------ settings
    def _request_cfg(self, attempt):
        if not self.connected or self.cfg_received:
            return
        if attempt >= 3:
            self.lora_msg.config(text="No answer from firmware", foreground="#c0392b")
            return
        self._send_cmd("GET")
        self.after(1500, lambda: self._request_cfg(attempt + 1))

    def read_settings(self):
        self.cfg_received = False
        self.lora_msg.config(text="Reading…", foreground="#555")
        self._request_cfg(0)

    def write_settings(self):
        try:
            freq_hz = int(round(float(self.combos["freq"].get().replace(",", ".")) * 1e6))
            bw = BW_MAP[self.combos["bw"].get()]
            sf = int(self.combos["sf"].get())
            cr = CR_MAP[self.combos["cr"].get()]
            pwr = int(self.combos["pwr"].get())
            pre = int(self.combos["pre"].get())
            sync = int(self.combos["sync"].get(), 0)
            crc = CRC_MAP[self.combos["crc"].get()]
        except (ValueError, KeyError):
            messagebox.showerror("Settings", "Some parameter has an invalid value.")
            return
        if not (860_000_000 <= freq_hz <= 1_020_000_000 and 6 <= pre <= 65535
                and 0 <= sync <= 255 and 7 <= sf <= 12 and -1 <= pwr <= 14):
            messagebox.showerror("Settings", "A parameter is out of range.")
            return
        cmd = (f"SET F={freq_hz} BW={bw} SF={sf} CR={cr} PWR={pwr} "
               f"PRE={pre} SYNC={sync} CRC={crc}")
        self.lora_msg.config(text="Writing…", foreground="#555")
        self._send_cmd(cmd)

    def _apply_cfg(self, text):
        kv = dict(t.split("=", 1) for t in text.split() if "=" in t)
        try:
            self.combos["freq"].set(f"{int(kv['F']) / 1e6:.3f}")
            self.combos["bw"].set(next(k for k, v in BW_MAP.items() if v == int(kv["BW"])))
            self.combos["sf"].set(kv["SF"])
            self.combos["cr"].set(next(k for k, v in CR_MAP.items() if v == int(kv["CR"])))
            self.combos["pwr"].set(kv["PWR"])
            self.combos["pre"].set(kv["PRE"])
            self.combos["sync"].set(f"0x{int(kv['SYNC']):02X}")
            self.combos["crc"].set("ON" if int(kv["CRC"]) else "OFF")
        except (KeyError, ValueError, StopIteration):
            self.lora_msg.config(text="Bad CFG from firmware", foreground="#c0392b")
            return
        self.cfg_received = True
        self.lora_msg.config(text="Settings read from the board", foreground="#1e8449")
        self._update_info()

    # ---------------------------------------------------------------- chat
    def send_message(self):
        text = self.msg_var.get().replace("\r", " ").replace("\n", " ").strip()
        if not text:
            return
        data = text.encode("utf-8")
        if len(data) > MAX_MSG_BYTES:
            messagebox.showwarning("Message", f"Too long: {len(data)} bytes (max {MAX_MSG_BYTES}).")
            return
        if self._send_raw(data + b"\n"):
            self.log(f"→ TX  {text}", "tx")
            self.msg_var.set("")

    # ---------------------------------------------------- incoming handling
    def _poll_queue(self):
        try:
            while True:
                kind, payload = self.q.get_nowait()
                if kind == "lost":
                    if self.connected:
                        self.disconnect()
                        self.log("Connection lost", "err")
                else:
                    self._handle_line(payload)
        except queue.Empty:
            pass
        self.after(50, self._poll_queue)

    def _handle_line(self, line: bytes):
        line = line.rstrip(b"\r")
        if not line.startswith(STX):
            return                           # сторонній текст (не наш протокол)
        body = line[1:]
        if body.startswith(b"CFG "):
            self._apply_cfg(body[4:].decode("ascii", "replace"))
        elif body == b"OK":
            self.lora_msg.config(text="Written, verifying…", foreground="#555")
            self.cfg_received = False
            self._request_cfg(0)             # перечитуємо реальні регістри
        elif body.startswith(b"RX "):
            parts = body.split(b" ", 3)
            rssi = parts[1].decode("ascii", "replace") if len(parts) > 1 else "?"
            snr = parts[2].decode("ascii", "replace") if len(parts) > 2 else "?"
            text = parts[3].decode("utf-8", "replace").strip("\r\n ") if len(parts) > 3 else ""
            self.log(f"← RX  [{rssi} dBm, SNR {snr} dB]  {text}", "rx")
            self.beep()
        elif body.startswith(b"ERR"):
            err = body.decode("ascii", "replace")
            self.lora_msg.config(text=err, foreground="#c0392b")
            self.log(err, "err")

    def _on_close(self):
        if self.connected:
            self.disconnect()
        self.destroy()


if __name__ == "__main__":
    App().mainloop()
