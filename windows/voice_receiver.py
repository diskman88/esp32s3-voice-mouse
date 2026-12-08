"""Receive independent 20 ms IMA ADPCM frames from mPython Remote."""

import argparse
import asyncio
from contextlib import suppress
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
from pathlib import Path
from queue import Empty, Full, Queue
import struct
from threading import Event, Thread
from uuid import UUID
import wave


SERVICE_UUID = UUID("55670000-8375-4ddd-9c4e-b1daab42f302")
STREAM_UUID = UUID("55670001-8375-4ddd-9c4e-b1daab42f302")
FORMAT = (1, 1, 16000, 320)
HEADER = struct.Struct("<BBHH")
STATE = struct.Struct("<hBB")
FRAME_BYTES = HEADER.size + STATE.size + FORMAT[3] // 2
SILENCE = bytes(FORMAT[3] * 2)
STEPS = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499,
    2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
)
INDEX_CHANGE = (-1, -1, -1, -1, 2, 4, 6, 8)


def decode_frame(packet):
    if len(packet) != FRAME_BYTES:
        raise ValueError("wrong audio frame length")
    predictor, index, reserved = STATE.unpack_from(packet, HEADER.size)
    if index > 88 or reserved:
        raise ValueError("invalid IMA ADPCM state")
    pcm = [predictor]
    encoded = packet[HEADER.size + STATE.size:]
    for i in range(FORMAT[3] - 1):
        code = (encoded[i // 2] >> (4 * (i % 2))) & 15
        step = STEPS[index]
        delta = (step >> 3) + ((step >> 2) if code & 1 else 0)
        delta += (step >> 1) if code & 2 else 0
        delta += step if code & 4 else 0
        predictor = max(-32768, min(32767, predictor + (-delta if code & 8 else delta)))
        pcm.append(predictor)
        index = max(0, min(88, index + INDEX_CHANGE[code & 7]))
    return struct.pack(f"<{len(pcm)}h", *pcm)


class PlaybackFormat:
    def __init__(self, rate, channels):
        self.factor = rate // FORMAT[2]
        self.channels = channels
        self.frames = FORMAT[3] * self.factor
        self.silence = bytes(self.frames * channels * 2)
        self.previous = None

    def convert(self, pcm):
        if pcm is None:
            self.previous = 0
            return self.silence
        if self.factor == self.channels == 1:
            return pcm
        source = struct.unpack(f"<{FORMAT[3]}h", pcm)
        previous = source[0] if self.previous is None else self.previous
        output = []
        for sample in source:
            for phase in range(1, self.factor + 1):
                value = previous + (sample - previous) * phase // self.factor
                output.extend((value,) * self.channels)
            previous = sample
        self.previous = previous
        return struct.pack(f"<{len(output)}h", *output)


class Recorder:
    def __init__(self, directory, playback, voice_access=None):
        self.directory = directory
        self.playback = playback
        self.voice_access = voice_access
        self.wav = None
        self.session = None
        self.timer = None

    def finish(self):
        if self.timer:
            self.timer.cancel()
            self.timer = None
        if self.wav:
            self.wav.close()
            self.wav = None
            self.pending_filename.rename(self.filename)
            print(f"Saved {self.filename} ({self.received} frames, {self.lost} missing)", flush=True)
        elif self.session is not None:
            print(f"Recording ended ({self.received} frames, {self.lost} missing)", flush=True)
        if self.session is not None and self.playback_dropped:
            print(f"Live playback queue dropped {self.playback_dropped} frames", flush=True)
        if self.session is not None and self.voice_access:
            self.voice_access.finish()
        self.session = None

    def start(self, session):
        self.finish()
        self.session = session
        self.expected = self.received = self.lost = self.playback_dropped = 0
        print("Recording started", flush=True)
        if self.voice_access:
            if not self.voice_access.output_ready.is_set():
                self.clear_playback()
            self.voice_access.begin()
        self.arm_timeout()

    def arm_timeout(self):
        if self.timer:
            self.timer.cancel()
        self.timer = asyncio.get_running_loop().call_later(1.5, self.finish)

    def disconnect(self):
        self.finish()
        self.clear_playback()

    def clear_playback(self):
        if self.playback is not None:
            while True:
                try:
                    self.playback.get_nowait()
                except Empty:
                    break

    def write(self, pcm):
        if self.wav:
            self.wav.writeframesraw(pcm)
        if self.playback is not None:
            try:
                self.playback.put_nowait(pcm)
            except Full:
                self.playback_dropped += 1

    def notification(self, _characteristic, packet):
        if len(packet) < HEADER.size:
            return
        version, flags, session, sequence = HEADER.unpack_from(packet)
        if version != FORMAT[0] or flags not in (0, 1, 2):
            return
        if flags == 2:
            if len(packet) == HEADER.size and session != self.session:
                self.start(session)
            return
        if flags and (len(packet) != HEADER.size or session != self.session):
            return
        try:
            pcm = None if flags else decode_frame(packet)
        except ValueError as exc:
            print(f"Discarding frame {sequence}: {exc}", flush=True)
            return
        if session != self.session:
            self.start(session)
        if not flags and not self.wav and self.directory is not None:
            self.filename = self.directory / f"voice-{datetime.now():%Y%m%d-%H%M%S-%f}.wav"
            self.pending_filename = self.filename.with_suffix(".wav.part")
            self.wav = wave.open(str(self.pending_filename), "wb")
            self.wav.setparams((1, 2, FORMAT[2], 0, "NONE", "not compressed"))
        gap = (sequence - self.expected) & 0xffff
        if gap >= 0x8000:
            return
        self.lost += gap
        if self.wav or self.playback is not None:
            for _ in range(min(gap, 50)):
                self.write(SILENCE)
        self.expected = (sequence + 1) & 0xffff
        if flags:
            self.finish()
            return
        self.write(pcm)
        self.received += 1
        self.arm_timeout()


async def receive(address, recorder, stop_stream=None, device_id=None):
    if stop_stream is not None:
        loop = asyncio.get_running_loop()
        task = asyncio.current_task()

        def wait_for_stop():
            stop_stream.readline()
            with suppress(RuntimeError):
                loop.call_soon_threadsafe(task.cancel)

        Thread(target=wait_for_stop, daemon=True).start()
        with suppress(asyncio.CancelledError):
            await receive(address, recorder, device_id=device_id)
        return
    while True:
        try:
            async with asyncio.timeout(15) as setup_timeout:
                await receive_connection(address, recorder, setup_timeout, device_id)
            print("Remote disconnected. Reconnecting...", flush=True)
        except (OSError, TimeoutError) as exc:
            print(f"Remote unavailable ({exc or 'connection timed out'}). Reconnecting...", flush=True)
        await asyncio.sleep(2)


async def receive_connection(address, recorder, setup_timeout, device_id=None):
    from winrt.windows.devices.bluetooth import BluetoothCacheMode, BluetoothConnectionStatus, BluetoothLEDevice
    from winrt.windows.devices.bluetooth.genericattributeprofile import (
        GattClientCharacteristicConfigurationDescriptorValue as Subscription,
        GattCommunicationStatus,
        GattSession,
    )

    if not address and not device_id:
        from bleak import BleakScanner
        target = await BleakScanner.find_device_by_name("mPython Remote", timeout=8)
        if target is None:
            raise ConnectionError("mPython Remote not found. Pass --address if Windows is already connected.")
        address = target.address

    loop = asyncio.get_running_loop()
    disconnected = asyncio.Event()
    if device_id:
        device = await BluetoothLEDevice.from_id_async(device_id)
    else:
        device = await BluetoothLEDevice.from_bluetooth_address_async(int(address.replace(":", ""), 16))
    if device is None:
        raise ConnectionError("Pair the remote in Windows Bluetooth settings first.")

    def on_connection_changed(sender, _):
        if sender.connection_status == BluetoothConnectionStatus.DISCONNECTED:
            loop.call_soon_threadsafe(disconnected.set)

    session = service = stream = value_token = connection_token = None
    notifications_enabled = False
    accepting_frames = True
    try:
        session = await GattSession.from_device_id_async(device.bluetooth_device_id)
        session.maintain_connection = True
        # Windows owns the HID services. Use its device-level service cache,
        # then ask only our custom service for its current characteristics.
        services = await device.get_gatt_services_with_cache_mode_async(BluetoothCacheMode.CACHED)
        service = next((item for item in services.services if item.uuid == SERVICE_UUID), None)
        if service is None:
            raise ConnectionError("Voice service not found. Reconnect or re-pair the remote.")
        chars = await service.get_characteristics_with_cache_mode_async(BluetoothCacheMode.UNCACHED)
        stream = next((item for item in chars.characteristics if item.uuid == STREAM_UUID), None)
        if stream is None:
            raise ConnectionError(f"Voice characteristic unavailable ({chars.status}).")
        result = await stream.read_value_with_cache_mode_async(BluetoothCacheMode.UNCACHED)
        if result.status != GattCommunicationStatus.SUCCESS:
            raise ConnectionError(f"Cannot read voice format ({result.status}).")
        descriptor = bytes(result.value)
        if len(descriptor) != 6 or HEADER.unpack(descriptor) != FORMAT:
            raise SystemExit(f"Unsupported recording format: {descriptor.hex()}")

        def deliver(sender, packet):
            if accepting_frames and not disconnected.is_set():
                recorder.notification(sender, packet)

        def on_frame(sender, event):
            loop.call_soon_threadsafe(deliver, sender, bytes(event.characteristic_value))

        value_token = stream.add_value_changed(on_frame)
        descriptors = await stream.get_descriptors_with_cache_mode_async(BluetoothCacheMode.UNCACHED)
        if descriptors.status != GattCommunicationStatus.SUCCESS:
            raise ConnectionError(f"Cannot refresh notification descriptor ({descriptors.status}).")
        status = await stream.write_client_characteristic_configuration_descriptor_async(Subscription.NOTIFY)
        if status != GattCommunicationStatus.SUCCESS:
            raise ConnectionError(f"Cannot subscribe to voice notifications ({status}).")
        notifications_enabled = True
        connection_token = device.add_connection_status_changed(on_connection_changed)
        if device.connection_status == BluetoothConnectionStatus.DISCONNECTED:
            return
        setup_timeout.reschedule(None)
        print(f"Ready, ATT MTU {session.max_pdu_size}. Hold B to record, release to save. Ctrl+C to stop.", flush=True)
        await disconnected.wait()
    finally:
        accepting_frames = False
        recorder.disconnect()
        if connection_token is not None:
            device.remove_connection_status_changed(connection_token)
        if value_token is not None:
            stream.remove_value_changed(value_token)
            if notifications_enabled and device.connection_status == BluetoothConnectionStatus.CONNECTED:
                with suppress(OSError, TimeoutError):
                    await asyncio.wait_for(
                        stream.write_client_characteristic_configuration_descriptor_async(Subscription.NONE), 2
                    )
        if service is not None:
            service.close()
        if session is not None:
            session.close()
        device.close()


def main(stop_stream=None):
    parser = argparse.ArgumentParser(description=__doc__)
    remote = parser.add_mutually_exclusive_group()
    remote.add_argument("--address", help="Bluetooth address when the HID device is already connected")
    remote.add_argument("--device-id", help=argparse.SUPPRESS)
    parser.add_argument("--directory", type=Path, default=Path("recordings"))
    parser.add_argument("--output-device", help="Optional Windows playback device name or index")
    parser.add_argument("--output-rate", type=int, choices=(16000, 48000), default=16000)
    parser.add_argument("--output-channels", type=int, choices=(1, 2), default=1)
    access = parser.add_mutually_exclusive_group()
    access.add_argument("--voice-access", action="store_true", help="Wake Voice Access during B-key recordings")
    access.add_argument("--voice-access-continuous", action="store_true",
                        help="Keep Voice Access listening on the virtual cable and gate audio with B")
    parser.add_argument("--save-wav", action="store_true", help="Save diagnostic WAVs in Voice Access mode")
    parser.add_argument("--voice-access-initial-listening", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--list-output-devices", action="store_true")
    args = parser.parse_args()
    if args.list_output_devices:
        import sounddevice as sd

        print(sd.query_devices())
        return
    voice_access_mode = args.voice_access or args.voice_access_continuous
    if voice_access_mode and args.output_device is None:
        parser.error("Voice Access modes require --output-device")
    if args.voice_access_initial_listening and not args.voice_access:
        parser.error("--voice-access-initial-listening requires --voice-access")
    recording_directory = None if voice_access_mode and not args.save_wav else args.directory
    if recording_directory is not None:
        recording_directory.mkdir(parents=True, exist_ok=True)
    if args.output_device is None:
        asyncio.run(receive(args.address, Recorder(args.directory, None), stop_stream, args.device_id))
        return

    voice_access = None
    if args.voice_access:
        from voice_access import VoiceAccess
        voice_access = VoiceAccess()
    # Buffer the beginning of a phrase while Windows confirms or retries wake.
    playback = Queue(maxsize=50 if voice_access else 5)
    playback_format = PlaybackFormat(args.output_rate, args.output_channels)
    stop_output = Event()
    output_ready = Event()

    def audio_callback(outdata, frames, time_info, status):
        pcm = None
        if not voice_access or voice_access.output_ready.is_set():
            try:
                pcm = playback.get_nowait()
            except Empty:
                pass
        outdata[:] = playback_format.convert(pcm)

    def play_audio():
        # Keep PortAudio's WASAPI COM initialization off the WinRT BLE thread.
        import sounddevice as sd

        device = int(args.output_device) if args.output_device.isdecimal() else args.output_device
        output_name = sd.query_devices(device, "output")["name"]
        if args.voice_access_continuous:
            default_name = sd.query_devices(kind="output")["name"].casefold()
            if default_name.startswith("cable in") and output_name.casefold().startswith("cable in"):
                raise SystemExit("Select your speakers or headphones as the Windows default output. "
                                 "Leave CABLE Input as the receiver's dedicated output.")
        with sd.RawOutputStream(device=device, samplerate=args.output_rate, channels=args.output_channels,
                                dtype="int16", blocksize=playback_format.frames, latency="low",
                                callback=audio_callback):
            print(f"Live output: {output_name} ({args.output_rate} Hz, {args.output_channels} channels)",
                  flush=True)
            output_ready.set()
            stop_output.wait()

    with ThreadPoolExecutor(max_workers=1) as thread:
        output = thread.submit(play_audio)
        try:
            while not output_ready.wait(0.1):
                if output.done():
                    output.result()
            asyncio.run(receive(args.address, Recorder(recording_directory, playback, voice_access),
                                stop_stream, args.device_id))
        finally:
            stop_output.set()
            if voice_access:
                voice_access.close()
        output.result()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
