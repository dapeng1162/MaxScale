import json
import os
import struct
from dataclasses import dataclass
from typing import Any


FRAME_HEADER = struct.Struct("!IHHQ")

HELLO = 1
READY = 2
SET_CONTEXT = 3
CONTEXT_READY = 4
CONTEXT_ERROR = 5
CLIENT_REQUEST = 6
CLIENT_RESPONSE = 7
CANCEL_REQUEST = 8
FATAL = 9
LOG = 10


@dataclass
class Frame:
    type: int
    flags: int
    request_id: int
    payload: bytes


def _read_exact(fd: int, size: int) -> bytes:
    chunks = []
    remaining = size
    while remaining:
        chunk = os.read(fd, remaining)
        if not chunk:
            raise EOFError("IPC channel closed")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def read_frame(fd: int) -> Frame:
    prefix = _read_exact(fd, FRAME_HEADER.size)
    frame_len, frame_type, flags, request_id = FRAME_HEADER.unpack(prefix)
    if frame_len < 12:
        raise ValueError("IPC frame length is shorter than the frame header")
    payload = _read_exact(fd, frame_len - 12)
    return Frame(frame_type, flags, request_id, payload)


def write_frame(fd: int, frame_type: int, request_id: int = 0, payload: bytes | str | dict[str, Any] = b"") -> None:
    if isinstance(payload, dict):
        payload = json.dumps(payload, separators=(",", ":")).encode("utf-8")
    elif isinstance(payload, str):
        payload = payload.encode("utf-8")

    header = FRAME_HEADER.pack(12 + len(payload), frame_type, 0, request_id)
    data = header + payload
    offset = 0
    while offset < len(data):
        offset += os.write(fd, data[offset:])


def decode_json(frame: Frame) -> dict[str, Any]:
    if not frame.payload:
        return {}
    return json.loads(frame.payload.decode("utf-8"))


def message_payload(message: str) -> dict[str, str]:
    return {"message": message}
