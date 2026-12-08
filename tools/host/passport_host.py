#!/usr/bin/env python3
"""Passport host agent — bridges the AI Passport's BLE voice streaming to n8n.

The device records 16 kHz mono PCM, encodes 20 ms frames as IMA ADPCM and
streams them over BLE notifications (protocol v1, service 7f0e0001-...).
This agent reassembles the frames, decodes them to a WAV file and posts it to
the n8n webhooks (voice-task / task-report), then reports success or error
back to the device via Control `host_state`.

Run on the Mac (same machine that runs this repo):
    pip3 install bleak requests
    python3 tools/host/passport_host.py --by PASSPORT-A

Voice intents come from the device:
    {"v":1,"type":"intent","mode":"task","by":"..."}                  -> /passport/voice-task
    {"v":1,"type":"intent","mode":"report","taskId":"...","by":"..."} -> /passport/task-report
"""

import argparse
import asyncio
import io
import json
import struct
import sys
import wave
from datetime import datetime

import requests
from bleak import BleakClient, BleakScanner

SERVICE_UUID = "7f0e0001-6a7b-4b6f-9d1a-564f4b494500"
CONTROL_UUID = "7f0e0002-6a7b-4b6f-9d1a-564f4b494500"
AUDIO_UUID = "7f0e0003-6a7b-4b6f-9d1a-564f4b494500"
INFO_UUID = "7f0e0004-6a7b-4b6f-9d1a-564f4b494500"

MAX_MISSING_FRAMES = 100
SESSION_TIMEOUT_S = 30
SAMPLE_RATE = 16000

# IMA ADPCM step table (standard)
IMA_STEP_TABLE = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
    3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
    10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
]
IMA_INDEX_TABLE = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


def decode_adpcm_frame(payload: bytes) -> list[int]:
    """Decode one 166-byte IMA ADPCM frame to 320 int16 samples."""
    predictor = struct.unpack("<h", payload[0:2])[0]
    step_index = payload[2]
    sample_count = struct.unpack("<H", payload[3:5])[0]
    samples = [predictor]
    for i in range(sample_count):
        nibble = payload[6 + i // 2] >> (4 * (i % 2)) & 0x0F
        step = IMA_STEP_TABLE[step_index]
        diff = 0
        if nibble & 4:
            diff += step
        if nibble & 2:
            diff += step >> 1
        if nibble & 1:
            diff += step >> 2
        diff += step >> 3
        if nibble & 8:
            diff = -diff
        predictor = max(-32768, min(32767, predictor + diff))
        step_index = max(0, min(88, step_index + IMA_INDEX_TABLE[nibble]))
        samples.append(predictor)
    return samples[:sample_count]


def frames_to_wav(frames: dict[int, bytes], final_sequence: int) -> bytes:
    """Reassemble ordered frames, decode ADPCM and wrap in a 16 kHz WAV."""
    missing = [seq for seq in range(final_sequence + 1) if seq not in frames]
    if len(missing) > MAX_MISSING_FRAMES:
        raise ValueError(f"too many missing frames: {len(missing)}")
    pcm: list[int] = []
    for seq in range(final_sequence + 1):
        payload = frames.get(seq)
        if payload is None:
            payload = struct.pack("<hBHB", 0, 0, 320, 0) + bytes(160)  # silence
        pcm.extend(decode_adpcm_frame(payload))

    buf = io.BytesIO()
    with wave.open(buf, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(SAMPLE_RATE)
        wav.writeframes(struct.pack(f"<{len(pcm)}h", *pcm))
    return buf.getvalue()


class PassportHost:
    def __init__(self, api_base: str, by: str):
        self.api_base = api_base.rstrip("/")
        self.by = by
        self.intent_mode = "task"
        self.intent_task_id = None
        self.frames: dict[int, bytes] = {}
        self.client: BleakClient | None = None

    # ------------------------------------------------------------ BLE I/O --
    async def send_control(self, obj: dict):
        assert self.client
        await self.client.write_gatt_char(CONTROL_UUID, json.dumps(obj).encode())

    async def send_state(self, state: str):
        await self.send_control({"v": 1, "type": "host_state", "state": state})

    # ------------------------------------------------------------- server --
    def submit_audio(self, wav_bytes: bytes) -> dict:
        """POST the recording to n8n according to the session intent."""
        intent_task_id = self.intent_task_id
        if self.intent_mode == "report" and intent_task_id:
            url = f"{self.api_base}/passport/task-report"
            fields = {"taskId": intent_task_id, "by": self.by}
        else:
            url = f"{self.api_base}/passport/voice-task"
            fields = {"by": self.by}
        files = {"audio": ("voice.wav", wav_bytes, "audio/wav")}
        r = requests.post(url, data=fields, files=files, timeout=90)
        print(f"[host] {url} -> HTTP {r.status_code}: {r.text[:160]}")
        r.raise_for_status()
        return r.json()

    # -------------------------------------------------------- audio queue --
    def on_audio(self, data: bytearray):
        if len(data) < 16:
            return
        magic, version = struct.unpack("<HB", data[0:3])
        session, sequence = struct.unpack("<II", data[4:12])
        part, count = data[12], data[13]
        payload_len = struct.unpack("<H", data[14:16])[0]
        payload = bytes(data[16:16 + payload_len])
        if magic != 0x5041 or version != 1:
            return
        key = f"{session}:{sequence}:{part}"
        if key in self._seen:
            return
        self._seen.add(key)
        self.frames.setdefault(sequence, b"") if count == 1 else None
        # Multi-fragment frames: accumulate by (session, sequence)
        entry = self._fragments.setdefault((session, sequence), {})
        entry[part] = payload
        if len(entry) == count:
            full = b"".join(entry[p] for p in sorted(entry))
            self._fragments.pop((session, sequence), None)
            self.frames[sequence] = full
            print(f"\r[host] frame {sequence + 1} ({len(self.frames)} frames)", end="")

    _seen: set = set()
    _fragments: dict = {}

    async def run(self, device_hint: str | None):
        while True:   # 外層:斷線自動重連
            try:
                await self.connect_and_serve(device_hint)
            except asyncio.CancelledError:
                raise
            except Exception as exc:  # noqa: BLE001
                print(f"[host] connection lost ({exc}); rescanning ...")
            self._ptt_session = None
            self._final_sequence = None
            self.frames.clear()
            self._seen.clear()
            self._fragments.clear()
            await asyncio.sleep(2)

    async def connect_and_serve(self, device_hint: str | None):
        device = None
        attempt = 0
        while device is None:
            attempt += 1
            print(f"[host] scanning for service {SERVICE_UUID} (attempt {attempt}) ...")
            device = await BleakScanner.find_device_by_filter(
                lambda d, ad: SERVICE_UUID.lower() in (ad.service_uuids or []),
                timeout=15.0,
            )
            if device is None and device_hint:
                device = await BleakScanner.find_device_by_name(device_hint, timeout=10.0)
            if device is None:
                print("[host] not found — open the TASKS page on the passport, retrying ...")

        print(f"[host] connecting to {device.name} ({device.address})")
        async with BleakClient(device) as client:
            self.client = client
            print(f"[host] connected, ATT MTU = {client.mtu_size}")
            if client.mtu_size < 185:
                print("[host] WARNING: MTU < 185; device may reject audio")

            async def on_control(_: int, data: bytearray):
                try:
                    msg = json.loads(data.decode())
                except json.JSONDecodeError:
                    return
                mtype = msg.get("type")
                if mtype == "hello":
                    print("[host] hello received — device ready")
                elif mtype == "ptt_down":
                    self._ptt_session = msg.get("sessionId")
                    print(f"\n[host] session {self._ptt_session} started — listening ...")
                elif mtype == "ptt_up":
                    self._final_sequence = msg.get("finalSequence")
                    print(f"\n[host] ptt_up, final sequence = {self._final_sequence}")
                elif mtype == "intent":
                    self.intent_mode = msg.get("mode", "task")
                    self.intent_task_id = msg.get("taskId")
                    print(f"[host] intent: {self.intent_mode} "
                          f"taskId={self.intent_task_id or '-'} by={msg.get('by')}")
                elif mtype == "device_error":
                    print(f"[host] device error: {msg.get('message')}")

            async def on_audio(_: int, data: bytearray):
                self.on_audio(data)

            await client.start_notify(CONTROL_UUID, on_control)
            await client.start_notify(AUDIO_UUID, on_audio)
            await self.send_control({
                "v": 1, "type": "hello", "device": "ai-passport", "fw": "0.1.0",
                "codec": "ima-adpcm", "sampleRate": 16000, "channels": 1,
                "frameMs": 20,
            })
            await self.send_state("ready")
            print("[host] ready — hold UP on the passport and speak\n")

            # 常駐會話循環:空閒等 ptt_down;說完收 ptt_up;解碼 WAV 並提交 n8n
            while True:
                if not client.is_connected:
                    raise ConnectionError("BLE disconnected")
                if self._ptt_session is None:
                    await asyncio.sleep(0.2)
                    continue

                self._ptt_session = None
                self.frames.clear()
                self._seen.clear()
                self._fragments.clear()

                if not await self.wait_for(
                        lambda: self._final_sequence is not None, 90, "ptt_up"):
                    print("[host] session ended without ptt_up, ignoring")
                    continue
                final = self._final_sequence
                self._final_sequence = None

                if final == 0xFFFFFFFF:
                    print("[host] empty session, ignoring")
                    continue

                await asyncio.sleep(0.5)          # 等尾段碎片
                await self.send_state("processing")
                try:
                    wav_bytes = frames_to_wav(self.frames, final)
                    print(f"[host] {len(wav_bytes)} bytes WAV, submitting ...")
                    result = self.submit_audio(wav_bytes)
                    ok = bool(result.get("ok"))
                    title = result.get("title") or ""
                    print(f"[host] {'OK' if ok else 'FAILED'}: {title or result.get('error')}")
                    await self.send_state("success" if ok else "error")
                except Exception as exc:  # noqa: BLE001
                    print(f"[host] submit failed: {exc}")
                    await self.send_state("error")


def main():
    parser = argparse.ArgumentParser(description="AI Passport BLE voice host")
    parser.add_argument("--api", default="https://n8n.dropstudio.design/webhook",
                        help="n8n passport API base URL")
    parser.add_argument("--by", default="PASSPORT-A", help="device name sent as `by`")
    parser.add_argument("--name", default=None, help="BLE name hint (fallback match)")
    args = parser.parse_args()

    host = PassportHost(args.api, args.by)
    try:
        asyncio.run(host.run(args.name))
    except KeyboardInterrupt:
        print("\n[host] bye")


if __name__ == "__main__":
    main()
