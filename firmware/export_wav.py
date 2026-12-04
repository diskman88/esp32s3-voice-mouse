import argparse
import io
import math
import struct
import wave
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description="Recover and check the stage 1 WAV from a serial log.")
    parser.add_argument("log", type=Path)
    parser.add_argument("wav", type=Path)
    parser.add_argument("--play", action="store_true")
    args = parser.parse_args()

    log = args.log.read_text(encoding="utf-8", errors="replace")
    begin = log.rfind("WAV_BEGIN")
    end = log.find("WAV_END", begin + len("WAV_BEGIN"))
    if begin < 0 or end < 0:
        parser.error("no complete WAV capture found")
    try:
        data = bytes.fromhex(log[begin + len("WAV_BEGIN"):end])
        with wave.open(io.BytesIO(data)) as wav:
            params = (wav.getframerate(), wav.getnchannels(), wav.getsampwidth(), wav.getnframes())
            pcm = wav.readframes(wav.getnframes())
    except (ValueError, wave.Error, EOFError) as exc:
        parser.error(str(exc))

    if params != (16000, 2, 2, 48000) or len(pcm) != 192000 or len(data) != 192044:
        parser.error(f"unexpected WAV format or length: {params}, {len(data)} bytes")

    args.wav.write_bytes(data)
    print("16000 Hz, 2 channels, 16-bit PCM, 48000 frames, 3.000 seconds")
    channels = list(zip(*struct.iter_unpack("<hh", pcm)))
    for index, samples in enumerate(channels, 1):
        peak = max(map(abs, samples))
        rms = math.sqrt(sum(sample * sample for sample in samples) / len(samples))
        clipped = sum(sample in (-32768, 32767) for sample in samples)
        print(f"Channel {index}: peak={peak}, RMS={rms:.1f}, clipped={clipped}")
    if args.play:
        import winsound

        winsound.PlaySound(str(args.wav.resolve()), winsound.SND_FILENAME)


if __name__ == "__main__":
    main()
