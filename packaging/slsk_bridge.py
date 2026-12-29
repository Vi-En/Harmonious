#!/usr/bin/env python3
"""Headless JSON-over-stdio bridge wrapping Nicotine+ (pynicotine 3.3.x).

GPL-3.0-or-later optional module for Harmonious.
"""

import json
import os
import queue
import sys
import threading
import time

# Preserve real stdout exclusively for JSON-over-stdio protocol; redirect library noise to stderr.
REAL_STDOUT = sys.stdout
sys.stdout = sys.stderr

# Prefer embedded headless pynicotine bundled alongside this script.
_SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
for _cand in (_SCRIPT_DIR, os.path.join(_SCRIPT_DIR, "vendor")):
    if os.path.isdir(os.path.join(_cand, "pynicotine")) and _cand not in sys.path:
        sys.path.insert(0, _cand)

try:
    import pynicotine
    from pynicotine.config import config
    from pynicotine.core import core
    from pynicotine.events import events
    from pynicotine.logfacility import log
    from pynicotine.slskmessages import FileAttribute
except Exception as exc:
    REAL_STDOUT.write(json.dumps({
        "event": "error",
        "message": f"pynicotine is unavailable: {exc}"
    }) + "\n")
    REAL_STDOUT.flush()
    sys.exit(1)

cmd_queue = queue.Queue()
active_token = None
connected = False
username = ""
running = True
stdout_lock = threading.Lock()
finished_emitted = set()

AUDIO_EXTS = {
    "flac", "wav", "wv", "ape", "alac", "m4a", "aiff", "aif",
    "mp3", "ogg", "opus", "dsf", "dff", "cue"
}


def emit(obj):
    with stdout_lock:
        REAL_STDOUT.write(json.dumps(obj) + "\n")
        REAL_STDOUT.flush()


def stdin_reader():
    try:
        for line in sys.stdin:
            line = line.strip()
            if not line:
                continue
            try:
                cmd_queue.put(json.loads(line))
            except json.JSONDecodeError as exc:
                emit({"event": "error", "message": f"Invalid JSON command: {exc}"})
    finally:
        cmd_queue.put({"cmd": "quit"})


def parse_file_attrs(attrs):
    bitrate = 0
    sample_rate = 0
    bit_depth = 0
    if isinstance(attrs, dict):
        bitrate = int(attrs.get(FileAttribute.BITRATE, 0) or 0)
        sample_rate = int(attrs.get(FileAttribute.SAMPLE_RATE, 0) or 0)
        bit_depth = int(attrs.get(FileAttribute.BIT_DEPTH, 0) or 0)
    return bitrate, sample_rate, bit_depth


def on_server_login(msg):
    global connected, username
    if getattr(msg, "success", False):
        connected = True
        username = config.sections["server"].get("login", "")
        emit({"event": "status", "connected": True, "username": username, "message": "Connected"})
        emit_wishes()
        emit_shares()
    else:
        connected = False
        reason = getattr(msg, "reason", "Login rejected")
        emit({"event": "status", "connected": False, "username": "", "message": str(reason)})


def on_server_disconnect(_msg):
    global connected
    connected = False
    emit({"event": "status", "connected": False, "username": "", "message": "Disconnected"})


def on_file_search_response(msg):
    global active_token
    if active_token is not None and getattr(msg, "token", None) != active_token:
        return
    user = getattr(msg, "username", "")
    queue_len = int(getattr(msg, "inqueue", 0) or 0)
    speed = int(getattr(msg, "ulspeed", 0) or 0)
    free_slot = bool(getattr(msg, "freeulslots", False))
    results = getattr(msg, "list", []) or []

    for item in results:
        if not item or len(item) < 4:
            continue
        _code, vpath, size, _ext, *rest = item
        attrs = rest[0] if rest else {}
        fn = vpath.split("\\")[-1].split("/")[-1]
        ext = os.path.splitext(fn)[1].lstrip(".").lower()
        if ext not in AUDIO_EXTS:
            continue
        bitrate, sample_rate, bit_depth = parse_file_attrs(attrs)
        emit({
            "event": "search_result",
            "user": user,
            "virtual_path": vpath,
            "filename": fn,
            "ext": ext,
            "size": int(size or 0),
            "bitrate": bitrate,
            "sample_rate": sample_rate,
            "bit_depth": bit_depth,
            "queue_len": queue_len,
            "speed": speed,
            "free_slot": free_slot
        })


def on_update_download(transfer, _update_parent=True):
    user = getattr(transfer, "username", "")
    vpath = getattr(transfer, "virtual_path", "")
    status = str(getattr(transfer, "status", ""))
    cur = int(getattr(transfer, "current_byte_offset", 0) or 0)
    total = int(getattr(transfer, "size", 0) or 0)
    speed = int(getattr(transfer, "speed", 0) or 0)
    fn = vpath.split("\\")[-1].split("/")[-1]
    emit({
        "event": "download_update",
        "user": user,
        "virtual_path": vpath,
        "filename": fn,
        "status": status,
        "current": cur,
        "total": total,
        "speed": speed
    })
    if status == "Finished":
        key = (user, vpath)
        if key not in finished_emitted:
            finished_emitted.add(key)
            local_path = ""
            try:
                local_path = core.downloads.get_complete_download_file_path(
                    user, vpath, total, getattr(transfer, "folder_path", None)
                )
            except Exception:
                folder = getattr(transfer, "folder_path", "") or config.sections["transfers"].get("downloaddir", "")
                local_path = os.path.join(folder, fn)
            emit({"event": "download_finished", "local_path": local_path, "filename": fn})


def on_update_upload(transfer, _update_parent=True):
    user = getattr(transfer, "username", "")
    vpath = getattr(transfer, "virtual_path", "")
    status = str(getattr(transfer, "status", ""))
    cur = int(getattr(transfer, "current_byte_offset", 0) or 0)
    total = int(getattr(transfer, "size", 0) or 0)
    speed = int(getattr(transfer, "speed", 0) or 0)
    fn = vpath.split("\\")[-1].split("/")[-1]
    emit({
        "event": "upload_update",
        "user": user,
        "virtual_path": vpath,
        "filename": fn,
        "status": status,
        "current": cur,
        "total": total,
        "speed": speed
    })


def on_shared_file_list_response(msg):
    user = getattr(msg, "username", "")
    files_out = []
    for folder_list in (getattr(msg, "list", []) or [], getattr(msg, "privatelist", []) or []):
        for folder_path, file_list in folder_list:
            for item in (file_list or []):
                if not item or len(item) < 3:
                    continue
                _code, name, size, *rest = item
                attrs = rest[1] if len(rest) >= 2 else {}
                vpath = f"{folder_path}\\{name}" if folder_path else name
                ext = os.path.splitext(name)[1].lstrip(".").lower()
                if ext not in AUDIO_EXTS:
                    continue
                bitrate, sample_rate, bit_depth = parse_file_attrs(attrs)
                files_out.append({
                    "virtual_path": vpath,
                    "folder": folder_path,
                    "filename": name,
                    "ext": ext,
                    "size": int(size or 0),
                    "bitrate": bitrate,
                    "sample_rate": sample_rate,
                    "bit_depth": bit_depth
                })
                if len(files_out) >= 2000:
                    break
            if len(files_out) >= 2000:
                break
    emit({"event": "user_shares", "user": user, "files": files_out})


def on_invalid_login():
    global connected
    connected = False
    emit({"event": "status", "connected": False, "username": "", "message": "Invalid Soulseek username or password"})


def emit_wishes():
    try:
        items = list(config.sections["server"].get("autosearch", []) or [])
    except Exception:
        items = []
    emit({"event": "wishes", "items": items})


def emit_shares():
    folders = []
    try:
        public_shares, buddy_shares, trusted_shares = core.shares.get_shared_folders()
        for group_name, grp in (("public", public_shares), ("buddy", buddy_shares), ("trusted", trusted_shares)):
            for vname, fpath in grp:
                folders.append({"virtual_name": vname, "path": fpath, "scope": group_name})
    except Exception:
        pass
    emit({"event": "shares", "folders": folders})


def on_wish_changed(_wish=None):
    emit_wishes()


def find_download(user, vpath):
    key = user + vpath
    t = core.downloads.transfers.get(key)
    if t is not None:
        return t
    for tr in core.downloads.transfers.values():
        if getattr(tr, "username", "") == user and getattr(tr, "virtual_path", "") == vpath:
            return tr
    return None


def handle_cmd(cmd_obj):
    global running, active_token
    cmd = cmd_obj.get("cmd", "")

    if cmd == "quit":
        running = False
        try:
            core.quit()
        except Exception:
            pass
        return

    if cmd == "status":
        emit({"event": "status", "connected": connected, "username": username,
              "message": "Connected" if connected else "Disconnected"})
        return

    if cmd == "set_download_dir":
        d = cmd_obj.get("path", "")
        if d:
            os.makedirs(d, exist_ok=True)
            config.sections["transfers"]["downloaddir"] = d
        return

    if cmd == "connect":
        d = cmd_obj.get("download_dir", "")
        if d:
            os.makedirs(d, exist_ok=True)
            config.sections["transfers"]["downloaddir"] = d
        u = cmd_obj.get("username", "").strip()
        p = cmd_obj.get("password", "")
        if u:
            config.sections["server"]["login"] = u
        if p:
            config.sections["server"]["passw"] = p
        if not config.sections["server"].get("login"):
            emit({"event": "error", "message": "No Soulseek username configured. Enter credentials to connect."})
            return
        try:
            core.connect()
        except Exception as exc:
            emit({"event": "error", "message": f"Connect failed: {exc}"})
        return

    if cmd == "disconnect":
        try:
            core.disconnect()
        except Exception:
            pass
        return

    if cmd == "search":
        term = cmd_obj.get("term", "").strip()
        if not term:
            return
        try:
            core.search.do_search(term, mode="global", switch_page=False)
            active_token = core.search.token
        except Exception as exc:
            emit({"event": "error", "message": f"Search failed: {exc}"})
        return

    if cmd == "download":
        user = cmd_obj.get("user", "")
        vpath = cmd_obj.get("virtual_path", "")
        size = int(cmd_obj.get("size", 0) or 0)
        folder = cmd_obj.get("download_dir", "") or config.sections["transfers"].get("downloaddir", "")
        if folder:
            os.makedirs(folder, exist_ok=True)
        try:
            core.downloads.enqueue_download(user, vpath, folder_path=folder, size=size)
        except Exception as exc:
            emit({"event": "error", "message": f"Download failed: {exc}"})
        return

    if cmd == "download_folder":
        user = cmd_obj.get("user", "").strip()
        files = cmd_obj.get("files", []) or []
        d = cmd_obj.get("download_dir", "")
        if d:
            os.makedirs(d, exist_ok=True)
            config.sections["transfers"]["downloaddir"] = d
        subfolder = cmd_obj.get("subfolder", "").strip()
        if subfolder:
            # Sanitize remote album folder name safely inside downloaddir
            safe_sub = os.path.basename(subfolder.replace("\\", "/").rstrip("/"))
            safe_sub = "".join(c for c in safe_sub if c not in '<>:"|?*').strip()
            target_dir = os.path.join(d or config.sections["transfers"]["downloaddir"], safe_sub) if safe_sub else (d or config.sections["transfers"]["downloaddir"])
        else:
            target_dir = d or config.sections["transfers"]["downloaddir"]
        os.makedirs(target_dir, exist_ok=True)
        for fi in files:
            vp = fi.get("virtual_path", "")
            sz = int(fi.get("size", 0) or 0)
            if user and vp:
                try:
                    core.downloads.enqueue_download(user, vp, path=target_dir, size=sz)
                except Exception as exc:
                    emit({"event": "error", "message": f"Folder download failed: {exc}"})
        return

    if cmd == "cancel_download":
        tr = find_download(cmd_obj.get("user", ""), cmd_obj.get("virtual_path", ""))
        if tr is not None:
            try:
                core.downloads.abort_downloads([tr])
            except Exception as exc:
                emit({"event": "error", "message": f"Cancel failed: {exc}"})
        return

    if cmd == "retry_download":
        tr = find_download(cmd_obj.get("user", ""), cmd_obj.get("virtual_path", ""))
        if tr is not None:
            try:
                core.downloads.retry_download(tr)
            except Exception as exc:
                emit({"event": "error", "message": f"Retry failed: {exc}"})
        return

    if cmd == "clear_finished":
        try:
            core.downloads.clear_downloads(statuses={"Finished"})
        except Exception as exc:
            emit({"event": "error", "message": f"Clear failed: {exc}"})
        return

    if cmd == "list_wishes":
        emit_wishes()
        return

    if cmd == "add_wish":
        term = cmd_obj.get("term", "").strip()
        if term:
            try:
                core.search.add_wish(term)
            except Exception as exc:
                emit({"event": "error", "message": f"Add wish failed: {exc}"})
            emit_wishes()
        return

    if cmd == "remove_wish":
        term = cmd_obj.get("term", "").strip()
        if term:
            try:
                core.search.remove_wish(term)
            except Exception as exc:
                emit({"event": "error", "message": f"Remove wish failed: {exc}"})
            emit_wishes()
        return

    if cmd == "get_shares":
        emit_shares()
        return

    if cmd == "add_share":
        folder = cmd_obj.get("path", "").strip()
        if folder and os.path.isdir(folder):
            try:
                core.shares.add_share(folder)
                config.write_configuration()
                core.shares.rescan_shares(use_thread=True)
            except Exception as exc:
                emit({"event": "error", "message": f"Add share failed: {exc}"})
            emit_shares()
        return

    if cmd == "remove_share":
        folder = cmd_obj.get("path", "").strip()
        if folder:
            try:
                core.shares.remove_share(folder)
                config.write_configuration()
                core.shares.rescan_shares(use_thread=True)
            except Exception as exc:
                emit({"event": "error", "message": f"Remove share failed: {exc}"})
            emit_shares()
        return

    if cmd == "rescan_shares":
        try:
            core.shares.rescan_shares(use_thread=True, force=True)
        except Exception as exc:
            emit({"event": "error", "message": f"Rescan shares failed: {exc}"})
        emit_shares()
        return

    if cmd == "browse_user":
        target = cmd_obj.get("user", "").strip()
        if target:
            try:
                core.userbrowse.browse_user(target, switch_page=False)
            except Exception as exc:
                emit({"event": "error", "message": f"Browse user failed: {exc}"})
        return


def main():
    for log_level in ("download", "upload"):
        log.add_log_level(log_level, is_permanent=False)
    config.load_config()
    core.init_components(enabled_components={
        "downloads", "network_filter", "search", "shares", "uploads", "userbrowse", "users"
    })

    events.connect("server-login", on_server_login)
    events.connect("server-disconnect", on_server_disconnect)
    events.connect("invalid-password", on_invalid_login)
    events.connect("invalid-username", on_invalid_login)
    events.connect("file-search-response", on_file_search_response)
    events.connect("update-download", on_update_download)
    events.connect("update-upload", on_update_upload)
    events.connect("shared-file-list-response", on_shared_file_list_response)
    events.connect("add-wish", on_wish_changed)
    events.connect("remove-wish", on_wish_changed)

    core.start()

    reader = threading.Thread(target=stdin_reader, daemon=True)
    reader.start()

    emit({
        "event": "ready",
        "version": "1.0",
        "pynicotine_path": os.path.dirname(pynicotine.__file__)
    })

    while running:
        try:
            while True:
                handle_cmd(cmd_queue.get_nowait())
        except queue.Empty:
            pass
        if not running:
            break
        events.process_thread_events()
        time.sleep(0.05)

    try:
        core.quit()
    except Exception:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
