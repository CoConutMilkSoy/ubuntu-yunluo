"""Credential automation retired. No password is read or transmitted."""
from ubuntu_serial import cmd
cmd("id; cat /sys/class/drm/card0-DSI-1/status")
