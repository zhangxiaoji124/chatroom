"""Read the administrator credential for local Chatroom command-line tools."""

import os
from pathlib import Path


def admin_password():
    configured = os.environ.get("CHATROOM_ADMIN_TOKEN", "").strip()
    if configured:
        return configured
    password_file = Path(__file__).resolve().parents[1] / "data" / "admin_password.txt"
    try:
        return password_file.read_text(encoding="utf-8").strip()
    except OSError:
        return ""
