from __future__ import annotations

from os import name
import queue
import threading
import tkinter as tk
from tkinter import messagebox
from pathlib import Path
from tkinter import filedialog

import ttkbootstrap as tb
ttk = tb

from serial.tools import list_ports

from simple_sd_host import HostError, SimpleSdHost

THEME = "darkly"


class SimpleSdUi:
    def __init__(self) -> None:
        self.root = tb.Window(themename=THEME)
        self.root.title("SD Card Manager")
        self.root.geometry("1280x720")
        self.root.minsize(900, 560)

        self.host: SimpleSdHost | None = None
        self.worker: threading.Thread | None = None
        self.event_queue: queue.Queue[tuple[str, object]] = queue.Queue()
        self.selected_file: Path | None = None
        self.selected_sd_name: str | None = None
        self.timeout = 360.0
        self.baud = 921600 

        self.port_var = tb.StringVar(value="")
        self.file_var = tb.StringVar(value="No file selected")
        self.status_var = tb.StringVar(value="Disconnected")
        self.summary_var = tb.StringVar(value="No SD listing loaded")
        self.progress_var = tb.DoubleVar(value=0.0)

        self._configure_style()
        self._build_ui()
        self.refresh_ports()
        self.root.after(60, self._drain_events)

    def _configure_style(self) -> None:
        style = ttk.Style()
        style.configure("Card.TLabelframe", padding=10)
        style.configure("Muted.TLabel", foreground="#5a6570")
        style.configure("Header.TLabel", font=("Segoe UI", 10, "bold"))

    def _build_ui(self) -> None:
        top = ttk.Frame(self.root, padding=(12, 10))
        top.pack(fill="x")
        ttk.Label(top, text="SD Card Manager", style="Header.TLabel").pack(side="left")
        ttk.Label(top, textvariable=self.status_var).pack(side="right")

        conn = ttk.Labelframe(self.root, text="Connection", style="Card.TLabelframe")
        conn.pack(fill="x", padx=12, pady=(0, 8))
        self.port_combo = ttk.Combobox(conn, textvariable=self.port_var, width=18, state="readonly")
        self.port_combo.pack(side="left")
        ttk.Button(conn, text="Refresh Ports", command=self.refresh_ports, bootstyle="secondary").pack(side="left", padx=(6, 0))
        ttk.Button(conn, text="Connect", command=self.connect, bootstyle="success").pack(side="left", padx=(6, 0))
        ttk.Button(conn, text="Disconnect", command=self.disconnect, bootstyle="danger-outline").pack(side="left", padx=(6, 0))
        ttk.Button(conn, text="Ping", command=lambda: self.run_task(self.do_ping), bootstyle="info-outline").pack(side="left", padx=(16, 0))
        ttk.Button(conn, text="Mount SD", command=lambda: self.run_task(self.do_mount), bootstyle="primary").pack(side="left", padx=(6, 0))
        ttk.Button(conn, text="Refresh SD Files", command=lambda: self.run_task(self.do_ls), bootstyle="primary-outline").pack(side="left", padx=(6, 0))

        content = ttk.Frame(self.root, padding=(12, 0, 12, 8))
        content.pack(fill="both", expand=True)
        content.columnconfigure(0, weight=3)
        content.columnconfigure(1, weight=2)
        content.rowconfigure(0, weight=1)

        files_card = ttk.Labelframe(content, text="SD Card Contents", style="Card.TLabelframe")
        files_card.grid(row=0, column=0, sticky="nsew", padx=(0, 8))
        ttk.Label(files_card, textvariable=self.summary_var, style="Muted.TLabel").pack(anchor="w")

        files_wrap = ttk.Frame(files_card)
        files_wrap.pack(fill="both", expand=True, pady=(6, 0))
        self.files_tree = ttk.Treeview(files_wrap, columns=("name", "size"), show="headings", height=14, selectmode = "browse")
        self.files_tree.heading("name", text="Name")
        self.files_tree.heading("size", text="Size (bytes)")
        self.files_tree.column("name", width=420, anchor="w")
        self.files_tree.column("size", width=120, anchor="e")
        self.files_tree.bind("<<TreeviewSelect>>", self.on_tree_select)
        y_scroll = ttk.Scrollbar(files_wrap, orient="vertical", command=self.files_tree.yview)
        self.files_tree.configure(yscrollcommand=y_scroll.set)
        self.files_tree.pack(side="left", fill="both", expand=True)
        y_scroll.pack(side="left", fill="y")

        file_button_row = ttk.Frame(files_card)
        file_button_row.pack(fill="x", pady=(8, 0))

        self.delete_btn = ttk.Button(
            file_button_row,
            text = "Delete Selected File",
            command=self.on_delete_clicked,
            bootstyle="danger",
            state="disabled",
        )
        self.delete_btn.pack(side="left")


        self.play_btn = ttk.Button(
            file_button_row,
            text = "Play Selected File",
            command=self.on_play_clicked,
            bootstyle="primary",
            state="disabled",
        )
        self.play_btn.pack(side="left", padx=(8,0))



        right_col = ttk.Frame(content)
        right_col.grid(row=0, column=1, sticky="nsew")
        right_col.rowconfigure(1, weight=1)

        upload = ttk.Labelframe(right_col, text="Upload from PC", style="Card.TLabelframe")
        upload.grid(row=0, column=0, sticky="ew")
        ttk.Label(upload, textvariable=self.file_var, wraplength=320).pack(anchor="w")
        actions = ttk.Frame(upload)
        actions.pack(fill="x", pady=(8, 0))
        ttk.Button(actions, text="Choose File", command=self.choose_file, bootstyle="secondary").pack(side="left")
        ttk.Button(actions, text="Upload to SD", command=lambda: self.run_task(self.do_upload), bootstyle="success").pack(side="left", padx=(6, 0))
        self.progress = ttk.Progressbar(upload, variable=self.progress_var, maximum=100.0, bootstyle="success-striped")
        self.progress.pack(fill="x", pady=(10, 0))

        log_card = ttk.Labelframe(right_col, text="Activity", style="Card.TLabelframe")
        log_card.grid(row=1, column=0, sticky="nsew", pady=(8, 0))
        self.log_text = tk.Text(log_card, wrap="word", height=14)
        self.log_text.pack(fill="both", expand=True)
        self.log_text.configure(state="disabled")

    def log(self, text: str) -> None:
        self.event_queue.put(("log", text))

    def _set_progress(self, value: float) -> None:
        self.event_queue.put(("progress", value))

    def _set_files(self, rows: list[tuple[str, int]]) -> None:
        self.event_queue.put(("files", rows))

    def on_tree_select(self, event) -> None:
        selected = self.files_tree.selection()

        if not selected:
            self.selected_sd_name = None
            self.delete_btn.configure(state="disabled")
            self.play_btn.configure(state="disabled")
            return

        
        item_id = selected[0]
        values = self.files_tree.item(item_id, "values")

        name = str(values[0])
        self.selected_sd_name = name
        self.delete_btn.configure(state="normal")

        if name.upper().endswith(".WAV"):
            self.play_btn.configure(state="normal")
        else:
            self.play_btn.configure(state="disabled")

        self.log(f"SD file selected: {name}")

    def on_delete_clicked(self) -> None:
        if not self.selected_sd_name:
            return
        if not messagebox.askyesno(
            "Delete file?",
            f"Delete '{self.selected_sd_name}' from the SD card?"
        ):
            return
        self.run_task(self.do_delete)

    def on_play_clicked(self) -> None:
        if not self.selected_sd_name:
            return
        self.run_task(self.do_play)

    def _drain_events(self) -> None:
        try:
            while True:
                kind, payload = self.event_queue.get_nowait()
                if kind == "log":
                    line = str(payload)
                    self.log_text.configure(state="normal")
                    self.log_text.insert("end", line + "\n")
                    self.log_text.see("end")
                    self.log_text.configure(state="disabled")
                elif kind == "progress":
                    self.progress_var.set(float(payload))
                elif kind == "files":
                    rows = payload
                    for item in self.files_tree.get_children():
                        self.files_tree.delete(item)
                    for name, size in rows:  # type: ignore[misc]
                        self.files_tree.insert("", "end", values=(name, size))
                    self.summary_var.set(f"{len(rows)} entries")
                elif kind == "disable_delete":
                    self.delete_btn.configure(state="disabled")
        except queue.Empty:
            pass
        self.root.after(60, self._drain_events)

    def refresh_ports(self) -> None:
        ports = [p.device for p in list_ports.comports()]
        self.port_combo["values"] = ports
        if ports and not self.port_var.get():
            self.port_var.set(ports[0])

    def connect(self) -> None:
        if self.host:
            return
        port = self.port_var.get()
        if not port:
            self.log("No COM port selected")
            return
        try:
            self.host = SimpleSdHost(port=port, baud=self.baud, timeout=self.timeout)
            self.status_var.set(f"Connected  ({port} @ {self.baud})")
            self.log("Connected")
        except Exception as exc:
            self.host = None
            self.log(f"Connect failed: {exc}")

    def disconnect(self) -> None:
        if self.host:
            self.host.close()
            self.host = None
        self.status_var.set("Disconnected")
        self.log("Disconnected")

    def choose_file(self) -> None:
        selected = filedialog.askopenfilename(title="Select file to upload")
        if not selected:
            return
        self.selected_file = Path(selected)
        self.file_var.set(str(self.selected_file))
        self.log(f"Selected {self.selected_file.name}")

    def run_task(self, task) -> None:
        if not self.host:
            self.log("Not connected")
            return
        if self.worker and self.worker.is_alive():
            self.log("Busy")
            return
        self.worker = threading.Thread(target=self._run_task_impl, args=(task,), daemon=True)
        self.worker.start()

    def _run_task_impl(self, task) -> None:
        try:
            task()
        except HostError as exc:
            self.log(f"Error: {exc}")
        except Exception as exc:
            self.log(f"Error: {exc}")

    def do_ping(self) -> None:
        assert self.host is not None
        self.log(self.host.ping())

    def do_mount(self) -> None:
        assert self.host is not None
        self.log(self.host.mount())

    def do_ls(self) -> None:
        assert self.host is not None
        rows = self.host.list_dir()
        self.log(f"+LIST {len(rows)}")
        self._set_files(rows)

    def do_delete(self) -> None:
        assert self.host is not None
        if not self.selected_sd_name:
            self.log("No SD file selected")
            return

        name = self.selected_sd_name

        self.log(f"Deleting {name}...")
        result = self.host.delete_file(name)
        self.log(f"Delete OK: {result}")

        rows = self.host.list_dir()
        self._set_files(rows)
        self.log(f"+LIST {len(rows)} after delete")

        self.selected_sd_name = None
        self.event_queue.put(("disable_delete", None))
    
    def do_play(self) -> None:
        assert self.host is not None
        if not self.selected_sd_name:
            self.log("No SD file selected")
            return
        name = self.selected_sd_name

        self.log(f"Playing: {self.selected_sd_name}")
        result = self.host.play_file(name)
        self.log(f"Play OK: {result}")

    def do_upload(self) -> None:
        assert self.host is not None
        if not self.selected_file:
            self.log("Choose a file first")
            return

        last_pct = {"v": -10}
        self._set_progress(0.0)

        def progress(done: int, total: int) -> None:
            pct = 100 if total == 0 else int((done * 100) / total)
            self._set_progress(float(pct))
            if pct >= last_pct["v"] + 10 or pct == 100:
                last_pct["v"] = pct
                self.log(f"upload {self.selected_file.name} {pct}%")

        sent = self.host.upload_file(self.selected_file, progress=progress)
        self._set_progress(100.0)
        self.log(f"Upload complete: {sent} bytes")

    def run(self) -> None:
        self.root.mainloop()


def main() -> int:
    app = SimpleSdUi()
    app.run()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
