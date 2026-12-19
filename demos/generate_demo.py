#!/usr/bin/env python3
"""Generate starter demo module demos/steroid_demo.it with embedded STFX chunk."""

import math
import os
import random
import struct

SAMPLE_RATE = 44100
C5_SPEED = 44100

# Schism Tracker: NOTE_FIRST = 1 (C-0), NOTE_MIDC = 61 (C-5).
# In .it pattern data, note byte = schism_note - 1 (C-5 = 60).
NOTE_C5 = 60
NOTE_D5 = 62
NOTE_DS5 = 63
NOTE_AS4 = 58
NOTE_GS4 = 56
NOTE_G4 = 55
NOTE_F4 = 53
NOTE_C4 = 48

# Steroid constants matching include/steroid.h and schism/steroid_io.c
STEROID_DB_FAST = 0
STEROID_DB_MED = 1
STEROID_DB_SLOW = 2

STEROID_TAP_A = 1 << 0
STEROID_TAP_B = 1 << 1
STEROID_TAP_C = 1 << 2
STEROID_TAP_D = 1 << 3

STEROID_ENTRY_SIZE = 104


def default_fx(sample_id: int) -> dict:
    return {
        "sample_id": sample_id,
        "bypass_flags": 0,
        "echo_taps": STEROID_TAP_A,
        "db_fms_mode": STEROID_DB_MED,
        "pitch_keep_formant": False,
        "pitch_wrap_loop": False,
        "pitch_semitones": 0,
        "pitch_cents": 0,
        "pitch_target_sec": 0.0,
        "eq_low_db": 0.0,
        "eq_mid_db": 0.0,
        "eq_hi_db": 0.0,
        "db_comp": 0.0,
        "db_make_db": 0.0,
        "echo_mix": 0.0,
        "echo_delay_ms": 300.0,
        "echo_fbk": 40.0,
        "echo_spread": 25.0,
        "echo_drive": 0.0,
        "echo_mod": 15.0,
        "echo_diff": 0.0,
        "echo_eq": 50.0,
        "rev_mix": 0.0,
        "rev_predelay_ms": 20.0,
        "rev_decay_sec": 2.5,
        "rev_damp": 35.0,
        "rev_shape": 50.0,
        "rev_diff": 70.0,
        "rev_mod": 25.0,
        "rev_eq": 50.0,
    }


def pack_stfx_chunk(entries: list[dict]) -> bytes:
    """Pack trailing STFX / XFTS chunk matching schism/steroid_io.c."""
    if not entries:
        return b""

    count = len(entries)
    payload_sz = 8 + count * STEROID_ENTRY_SIZE
    total_chunk_size = 20 + payload_sz

    hdr = struct.pack("<4sIIII", b"STFX", 1, payload_sz, count, STEROID_ENTRY_SIZE)
    body = bytearray()
    for fx in entries:
        rec = struct.pack(
            "<HHBBBBhh22fI",
            fx["sample_id"],
            fx["bypass_flags"],
            fx["echo_taps"] & 0x0F,
            fx["db_fms_mode"],
            1 if fx["pitch_keep_formant"] else 0,
            1 if fx["pitch_wrap_loop"] else 0,
            fx["pitch_semitones"],
            fx["pitch_cents"],
            fx["pitch_target_sec"],
            fx["eq_low_db"],
            fx["eq_mid_db"],
            fx["eq_hi_db"],
            fx["db_comp"],
            fx["db_make_db"],
            fx["echo_mix"],
            fx["echo_delay_ms"],
            fx["echo_fbk"],
            fx["echo_spread"],
            fx["echo_drive"],
            fx["echo_mod"],
            fx["echo_diff"],
            fx["echo_eq"],
            fx["rev_mix"],
            fx["rev_predelay_ms"],
            fx["rev_decay_sec"],
            fx["rev_damp"],
            fx["rev_shape"],
            fx["rev_diff"],
            fx["rev_mod"],
            fx["rev_eq"],
            0,  # reserved trailing uint32
        )
        assert len(rec) == STEROID_ENTRY_SIZE
        body.extend(rec)

    ftr = struct.pack("<I4s", total_chunk_size, b"XFTS")
    return hdr + bytes(body) + ftr


def synth_warm_rhodes_pad(num_frames: int, sr: float) -> list[int]:
    """Warm Rhodes / analog synth pad chord (~2.35s) rich in harmonics & formants."""
    # Rich Fmaj9 voicing (Hz): F3, A3, C4, E4, G4 (played -3st -> Dmaj9 feel!)
    voices = [
        (174.614, 0.28),
        (220.000, 0.22),
        (261.626, 0.22),
        (329.628, 0.18),
        (391.995, 0.14),
    ]
    dur = num_frames / sr
    out: list[int] = []

    for i in range(num_frames):
        t = i / sr
        att = min(1.0, t / 0.014)
        rel = min(1.0, max(0.0, (dur - t) / 0.16))
        body_env = 0.72 + 0.28 * math.exp(-t * 1.4)
        tine_env = math.exp(-t * 11.5)
        trem = 0.88 + 0.12 * math.sin(2.0 * math.pi * 4.2 * t)
        chorus = 1.0 + 0.0022 * math.sin(2.0 * math.pi * 1.9 * t)

        f1 = 460.0 + 180.0 * (0.5 + 0.5 * math.sin(2.0 * math.pi * 0.42 * t))
        f2 = 1150.0 + 420.0 * (0.5 + 0.5 * math.sin(2.0 * math.pi * 0.31 * t + 0.9))

        sample = 0.0
        for v_idx, (f0, v_amp) in enumerate(voices):
            base = f0 * chorus
            # Warm Rhodes fundamental + soft odd/even harmonics + bell tine transient
            v_sum = math.sin(2.0 * math.pi * base * t + v_idx * 0.4)
            v_sum += 0.42 * math.sin(2.0 * math.pi * base * 2.0 * t + 0.2) * (0.65 + 0.35 * tine_env)
            v_sum += 0.22 * math.sin(2.0 * math.pi * base * 3.0 * t + 0.5) * (0.5 + 0.5 * tine_env)
            v_sum += 0.12 * math.sin(2.0 * math.pi * base * 4.0 * t) * tine_env
            v_sum += 0.16 * tine_env * math.sin(2.0 * math.pi * base * 7.0 * t)
            # Subtle resonant vocal-synth shimmer for audible Keep Formant contrast
            for h in range(2, 8):
                hf = base * h
                g = math.exp(-((hf - f1) / 210.0) ** 2) + 0.6 * math.exp(-((hf - f2) / 310.0) ** 2)
                v_sum += (0.09 / h) * g * math.sin(2.0 * math.pi * hf * t)
            sample += v_amp * v_sum

        val = math.tanh(sample * 0.85) * att * rel * body_env * trem * 0.58
        pcm = max(-32767, min(32767, int(round(val * 32767.0))))
        out.append(pcm)

    return out


def synth_punchy_bass(num_frames: int, sr: float) -> list[int]:
    """Punchy analog synth bass (~0.65s) designed for EQ + Variable-Mu DB."""
    f0 = 130.813  # C3 so C-5 sits firmly in bass register
    dur = num_frames / sr
    out: list[int] = []

    for i in range(num_frames):
        t = i / sr
        att = min(1.0, t / 0.004)
        amp_env = math.exp(-t * 3.2) * min(1.0, max(0.0, (dur - t) / 0.035))
        filt_harm = 2.0 + 9.0 * math.exp(-t * 14.0)

        sig = 0.70 * math.sin(2.0 * math.pi * (f0 * 0.5) * t)  # Sub octave
        for h in range(1, 13):
            if h > filt_harm + 3.0:
                break
            lp = 1.0 / (1.0 + (h / filt_harm) ** 2.6)
            sig += (lp / h) * 0.68 * math.sin(2.0 * math.pi * f0 * h * t + 0.15 * h)

        val = math.tanh(sig * 1.45) * att * amp_env * 0.72
        pcm = max(-32767, min(32767, int(round(val * 32767.0))))
        out.append(pcm)

    return out


def synth_crisp_snare(num_frames: int, sr: float) -> list[int]:
    """Crisp tight snare drum (~0.40s) designed for stereo Reverb showcase."""
    rng = random.Random(20261218)
    dur = num_frames / sr
    out: list[int] = []
    phase = 0.0
    lp_noise = 0.0
    hp_prev = 0.0

    for i in range(num_frames):
        t = i / sr
        body_freq = 165.0 + 115.0 * math.exp(-t * 55.0)
        phase += 2.0 * math.pi * body_freq / sr
        body = math.sin(phase) * math.exp(-t * 20.0)

        white = rng.uniform(-1.0, 1.0)
        lp_noise = 0.70 * lp_noise + 0.30 * white
        hp_noise = white - 0.58 * hp_prev
        hp_prev = white
        wires = (0.68 * hp_noise + 0.32 * lp_noise) * math.exp(-t * 13.5)

        att = min(1.0, t / 0.0015)
        tail = min(1.0, max(0.0, (dur - t) / 0.025))
        val = (0.44 * body + 0.62 * wires) * att * tail * 0.74
        pcm = max(-32767, min(32767, int(round(val * 32767.0))))
        out.append(pcm)

    return out


def synth_sub_kick(num_frames: int, sr: float) -> list[int]:
    """Tight neutral Sub/Kick (~0.35s) left clean / auto-bypassed."""
    dur = num_frames / sr
    out: list[int] = []
    phase = 0.0

    for i in range(num_frames):
        t = i / sr
        freq = 48.0 + 135.0 * math.exp(-t * 38.0)
        phase += 2.0 * math.pi * freq / sr
        click = math.sin(2.0 * math.pi * 1900.0 * t) * math.exp(-t * 280.0) * 0.25
        sub = math.sin(phase) * math.exp(-t * 7.8)
        att = min(1.0, t / 0.001)
        tail = min(1.0, max(0.0, (dur - t) / 0.025))
        val = math.tanh((sub + click) * 1.15) * att * tail * 0.78
        pcm = max(-32767, min(32767, int(round(val * 32767.0))))
        out.append(pcm)

    return out


def pack_it_pattern(rows: int, cells: dict[tuple[int, int], tuple[int, int, int | None]]) -> bytes:
    """Pack a 64-channel IT pattern (header + packed rows)."""
    body = bytearray()
    for row in range(rows):
        for chan in range(8):
            cell = cells.get((row, chan))
            if cell is not None:
                note_it, sample_num, vol = cell
                mask = 0x01 | 0x02  # ITNOTE_NOTE | ITNOTE_SAMPLE
                if vol is not None:
                    mask |= 0x04  # ITNOTE_VOLUME
                body.append((chan + 1) | 0x80)
                body.append(mask)
                body.append(note_it)
                body.append(sample_num)
                if vol is not None:
                    body.append(vol)
        body.append(0x00)  # end of row

    header = struct.pack("<HHHH", len(body), rows, 0, 0)
    return header + bytes(body)


def make_its_header(filename12: bytes, name26: bytes, length: int, c5speed: int, sample_ptr: int) -> bytes:
    """Build 80-byte IT sample header matching fmt/its.c struct it_sample."""
    fn = filename12[:12].ljust(12, b"\x00")
    nm = name26[:25].ljust(26, b"\x00")
    flags = 0x01 | 0x02  # sample data present | 16-bit mono uncompressed
    cvt = 0x01           # signed PCM
    dfp = 32             # center pan, pan disabled
    hdr = struct.pack(
        "<4s12sBBBB26sBBIIIIIIIBBBB",
        b"IMPS",
        fn,
        0,      # zero
        64,     # gvl
        flags,
        64,     # vol
        nm,
        cvt,
        dfp,
        length,
        0,      # loopbegin
        0,      # loopend
        c5speed,
        0,      # susloopbegin
        0,      # susloopend
        sample_ptr,
        0, 0, 0, 0,
    )
    assert len(hdr) == 80
    return hdr


def build_it_file(out_path: str) -> dict:
    smp_frames = [
        int(round(2.35 * SAMPLE_RATE)),  # 01: Warm Rhodes/Synth Pad (~2.35s = 103635)
        int(round(0.65 * SAMPLE_RATE)),  # 02: Punchy Bass (~0.65s = 28665)
        int(round(0.40 * SAMPLE_RATE)),  # 03: Crisp Snare (~0.40s = 17640)
        int(round(0.35 * SAMPLE_RATE)),  # 04: Sub/Kick (~0.35s = 15435)
    ]

    pcms = [
        synth_warm_rhodes_pad(smp_frames[0], float(SAMPLE_RATE)),
        synth_punchy_bass(smp_frames[1], float(SAMPLE_RATE)),
        synth_crisp_snare(smp_frames[2], float(SAMPLE_RATE)),
        synth_sub_kick(smp_frames[3], float(SAMPLE_RATE)),
    ]
    raws = [struct.pack(f"<{len(p)}h", *p) for p in pcms]

    # Clean musical 64-row pattern (Speed=6, Tempo=90) across Ch1..Ch4
    pattern_rows = 64
    cells: dict[tuple[int, int], tuple[int, int, int | None]] = {}

    # Ch 1 (idx 0): Sample 01 Warm Rhodes/Synth Pad
    for row, note in [(0, NOTE_C5), (16, NOTE_AS4), (32, NOTE_GS4), (48, NOTE_G4)]:
        cells[(row, 0)] = (note, 1, 56)

    # Ch 2 (idx 1): Sample 02 Punchy Bass
    bass_line = [
        (0, NOTE_C5), (6, NOTE_C5), (8, NOTE_D5), (14, NOTE_C5),
        (16, NOTE_AS4), (22, NOTE_AS4), (24, NOTE_C5), (30, NOTE_AS4),
        (32, NOTE_GS4), (38, NOTE_GS4), (40, NOTE_AS4), (46, NOTE_G4),
        (48, NOTE_G4), (54, NOTE_G4), (56, NOTE_AS4), (60, NOTE_D5),
    ]
    for row, note in bass_line:
        cells[(row, 1)] = (note, 2, 54)

    # Ch 3 (idx 2): Sample 03 Crisp Snare
    for row in [4, 12, 20, 28, 36, 44, 52, 60]:
        cells[(row, 2)] = (NOTE_C5, 3, 52)
    cells[(62, 2)] = (NOTE_D5, 3, 36)

    # Ch 4 (idx 3): Sample 04 Sub/Kick (neutral / auto-bypassed)
    for row in [0, 6, 8, 16, 22, 24, 32, 38, 40, 48, 56]:
        cells[(row, 3)] = (NOTE_C5, 4, 60)

    pat_blob = pack_it_pattern(pattern_rows, cells)

    songname = b"Schism Steroid Demo"[:25].ljust(26, b"\x00")
    orders = bytes([0, 255])  # Order 0 -> Pattern 0, END
    ordnum = len(orders)
    insnum = 0
    smpnum = 4
    patnum = 1

    header_size = 0xC0
    para_table_size = 4 * (insnum + smpnum + patnum)
    smp_hdr_base = header_size + ordnum + para_table_size
    smp_hdr_offsets = [smp_hdr_base + i * 80 for i in range(smpnum)]
    pat_offset = smp_hdr_base + smpnum * 80

    pcm_offsets = []
    cur = pat_offset + len(pat_blob)
    for raw in raws:
        pcm_offsets.append(cur)
        cur += len(raw)

    # Subtle stereo spread on Ch1..Ch4
    chnpan = [28, 32, 38, 32] + [32] * 60
    chnvol = [64] * 64

    # IT Header: Stereo (1) | Linear slides (8) | Old effects (16) | Compat Gxx (32)
    hdr = struct.pack(
        "<4s26sBBHHHHHHHHBBBBBBHII64B64B",
        b"IMPM",
        songname,
        4,       # hilight_minor
        16,      # hilight_major
        ordnum,
        insnum,
        smpnum,
        patnum,
        0x0214,  # cwtv (IT 2.14)
        0x0214,  # cmwt (IT 2.14)
        0x0039,  # flags
        0x0004,  # special (row highlight)
        128,     # globalvol
        48,      # mv (mix volume)
        6,       # speed
        90,      # tempo
        128,     # sep
        0,       # pwd
        0,       # msglength
        0,       # msgoffset
        0,       # reserved
        *chnpan,
        *chnvol,
    )
    assert len(hdr) == header_size

    smp_hdrs = b"".join([
        make_its_header(b"WARMPAD.WAV",  b"Warm Rhodes Pad.WAV", smp_frames[0], C5_SPEED, pcm_offsets[0]),
        make_its_header(b"PUNCHBAS.WAV", b"Punchy Bass.WAV",     smp_frames[1], C5_SPEED, pcm_offsets[1]),
        make_its_header(b"CRISPSNR.WAV", b"Crisp Snare.WAV",     smp_frames[2], C5_SPEED, pcm_offsets[2]),
        make_its_header(b"SUBKICK.WAV",  b"Sub Kick.WAV",        smp_frames[3], C5_SPEED, pcm_offsets[3]),
    ])

    para_bytes = struct.pack("<4I1I", *smp_hdr_offsets, pat_offset)

    # Embedded Steroid FX settings (Sample 04 stays neutral/auto-bypassed!)
    fx1 = default_fx(1)
    fx1["eq_low_db"] = 3.5
    fx1["eq_mid_db"] = -1.5
    fx1["eq_hi_db"] = 2.5
    fx1["db_comp"] = 45.0
    fx1["db_fms_mode"] = STEROID_DB_MED  # AUTO
    fx1["db_make_db"] = 3.0
    fx1["pitch_semitones"] = -3
    fx1["pitch_keep_formant"] = True
    fx1["echo_mix"] = 28.0
    fx1["echo_delay_ms"] = 280.0
    fx1["echo_fbk"] = 42.0
    fx1["echo_taps"] = STEROID_TAP_A | STEROID_TAP_B
    fx1["rev_mix"] = 32.0
    fx1["rev_decay_sec"] = 3.2

    fx2 = default_fx(2)
    fx2["eq_low_db"] = 4.5
    fx2["eq_mid_db"] = -2.0
    fx2["eq_hi_db"] = 1.5
    fx2["db_comp"] = 55.0
    fx2["db_fms_mode"] = STEROID_DB_FAST
    fx2["db_make_db"] = 2.5

    fx3 = default_fx(3)
    fx3["rev_mix"] = 34.0
    fx3["rev_predelay_ms"] = 14.0
    fx3["rev_decay_sec"] = 1.9
    fx3["rev_damp"] = 30.0

    stfx_chunk = pack_stfx_chunk([fx1, fx2, fx3])

    with open(out_path, "wb") as f:
        f.write(hdr)
        f.write(orders)
        f.write(para_bytes)
        f.write(smp_hdrs)
        f.write(pat_blob)
        for raw in raws:
            f.write(raw)
        f.write(stfx_chunk)

    return {
        "frames": smp_frames,
        "stfx_bytes": len(stfx_chunk),
        "total_bytes": os.path.getsize(out_path),
    }


def main() -> None:
    demo_dir = os.path.dirname(os.path.abspath(__file__))
    it_path = os.path.join(demo_dir, "steroid_demo.it")
    info = build_it_file(it_path)

    print(f"Generated {it_path} ({info['total_bytes']} bytes, STFX chunk {info['stfx_bytes']} bytes)")
    for idx, frames in enumerate(info["frames"], start=1):
        print(f"  Sample {idx:02d}: {frames} frames ({frames / C5_SPEED:.4f}s @ {C5_SPEED} Hz)")


if __name__ == "__main__":
    main()
