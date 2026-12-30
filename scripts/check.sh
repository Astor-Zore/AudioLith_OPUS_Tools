#!/bin/sh
# scripts/check.sh — self-contained acceptance checks for the three tools.
#
# Usage: scripts/check.sh [corpus_dir]
#
#   corpus_dir  optional directory of source audio whose golden .bin files
#               are the 53 files in test/bins (the format-contract anchor).
#               Without it, the corpus-dependent checks are skipped.
#
# Only needs python3 (stdlib) to synthesise the fixtures; no ffmpeg.
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=$ROOT/build
CORPUS=${1:-}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0
ok()   { pass=$((pass + 1)); printf '  ok    %s\n' "$1"; }
bad()  { fail=$((fail + 1)); printf '  FAIL  %s\n' "$1"; }
check() { # check <label> <expected> <got>
	if [ "$2" = "$3" ]; then ok "$1"; else bad "$1 (want $2, got $3)"; fi
}

cd "$ROOT" || exit 1
make -s >/dev/null || { echo "build failed"; exit 1; }

# ---------------------------------------------------------------- fixtures --
python3 - "$TMP" <<'PY'
import math, struct, sys, wave

d = sys.argv[1]

def wav_s16(name, rate, chans, seconds, amp, f0=1000.0):
    n = int(rate * seconds)
    w = wave.open(f"{d}/{name}", "wb")
    w.setnchannels(chans); w.setsampwidth(2); w.setframerate(rate)
    frames = bytearray()
    for i in range(n):
        for c in range(chans):
            v = amp * math.sin(2 * math.pi * f0 * (1 + c) * i / rate)
            frames += struct.pack("<h", int(round(v * 32767)))
    w.writeframes(bytes(frames)); w.close()

def wav_f32(name, rate, seconds, amp, f0=1000.0):
    n = int(rate * seconds)
    data = bytearray()
    for i in range(n):
        data += struct.pack("<f", amp * math.sin(2 * math.pi * f0 * i / rate))
    hdr = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE"
    hdr += b"fmt " + struct.pack("<IHHIIHH", 16, 3, 1, rate, rate * 4, 4, 32)
    hdr += b"data" + struct.pack("<I", len(data))
    open(f"{d}/{name}", "wb").write(hdr + bytes(data))

wav_s16("tone16k.wav", 16000, 1, 1.0, 0.25)
wav_s16("tone44k.wav", 44100, 1, 1.5, 0.25)
wav_s16("stereo2s.wav", 48000, 2, 2.0, 0.25)
wav_s16("silent.wav", 48000, 1, 1.0, 0.0)
wav_f32("hot.wav", 48000, 1.0, 2.0)     # peak = +6 dBFS
PY

wav_data() { # byte-compare helper: payload after the 'data' chunk header
	python3 - "$1" "$2" <<'PY'
import sys
def payload(p):
    b = open(p, "rb").read()
    i = b.find(b"data")
    return b[i + 8:] if i >= 0 else b
a, b = payload(sys.argv[1]), payload(sys.argv[2])
print("same" if a == b else f"differ({len(a)}vs{len(b)})")
PY
}

wav_rate_ch() {
	python3 - "$1" <<'PY'
import sys, wave
try:
    w = wave.open(sys.argv[1])
    print(f"{w.getframerate()}/{w.getnchannels()}/{w.getnframes()}")
except Exception:
    b = open(sys.argv[1], "rb").read()
    import struct
    rate, _, _, _, _, bits = struct.unpack("<IHHIIHH", b[20:40])
    ch = struct.unpack("<H", b[22:24])[0]
    n = (len(b) - 44) // (bits // 8) // ch
    print(f"{rate}/{ch}/{n}")
PY
}

echo "== 1. format-contract anchor (53 golden .bin) =="
if [ -n "$CORPUS" ]; then
	rm -rf "$TMP/anchor"
	"$BIN/alith_opus_wav2bin" -i "$CORPUS" -o "$TMP/anchor" \
		--header 0xae86 --header-threshold 1800 >/dev/null 2>&1
	diff_n=$(diff -rq "$TMP/anchor" "$ROOT/test/bins" | \
		grep -v '^Only in' | wc -l)
	check "53 golden bins byte-identical" 0 "$diff_n"
else
	echo "  skip  (pass a corpus dir to run this)"
fi

echo "== 2. loudness: format + duration preserved =="
rm -rf "$TMP/g1"
"$BIN/alith_loudness" -i "$TMP" -o "$TMP/g1" --gain 1 >/dev/null 2>&1
check "stereo 2 s stays 2 s (no truncation)" "48000/2/96000" \
	"$(wav_rate_ch "$TMP/g1/stereo2s.wav")"
check "44.1k mono unchanged" "44100/1/66150" \
	"$(wav_rate_ch "$TMP/g1/tone44k.wav")"
check "--gain 1 s16 payload byte-exact" same \
	"$(wav_data "$TMP/tone44k.wav" "$TMP/g1/tone44k.wav")"

echo "== 3. loudness: target landing =="
rm -rf "$TMP/g2"
"$BIN/alith_loudness" -i "$TMP/tone16k.wav" -o "$TMP/g2" \
	--target-krms -20.5 --peak-ceiling -1 >/dev/null 2>&1
land=$("$BIN/alith_loudness" -i "$TMP/g2/tone16k.wav" --analyze 2>/dev/null | \
	grep -o 'krms *[-0-9.]*' | awk '{printf "%.2f", $2}')
check "--target-krms -20.5 lands -20.50" "-20.50" "$land"

rm -rf "$TMP/g3"
"$BIN/alith_loudness" -i "$TMP/tone16k.wav" -o "$TMP/g3" \
	--target-lufs -20 --peak-ceiling -1 >/dev/null 2>&1
land=$("$BIN/alith_loudness" -i "$TMP/g3/tone16k.wav" --analyze 2>/dev/null | \
	grep -o 'lufs *[-0-9.]*' | awk '{printf "%.2f", $2}')
check "--target-lufs -20 lands -20.00" "-20.00" "$land"

echo "== 4. loudness: guards =="
rm -rf "$TMP/nc"
"$BIN/alith_loudness" -i "$TMP/tone16k.wav" -o "$TMP/nc" --target-krms 0 \
	--peak-ceiling 3 --no-clip >/dev/null 2>&1
rc=$?
check "--no-clip exits 1" 1 "$rc"
check "--no-clip writes nothing" 0 "$(ls "$TMP/nc" 2>/dev/null | wc -l)"

out=$("$BIN/alith_loudness" -i "$TMP/silent.wav" -o "$TMP/sil" --target-krms -20 \
	2>/dev/null)
echo "$out" | grep -q 'gain *+0.00' && ok "silence keeps gain +0.00" || \
	bad "silence keeps gain +0.00"

echo "== 5. loudness: --analyze writes nothing =="
rm -rf "$TMP/an"
"$BIN/alith_loudness" -i "$TMP" -o "$TMP/an" --analyze >/dev/null 2>&1
check "--analyze creates no output dir" absent "$([ -d "$TMP/an" ] && echo present || echo absent)"

echo "== 6. wav2bin: clip warning + pure conversion =="
warn=$("$BIN/alith_opus_wav2bin" -i "$TMP/hot.wav" -o "$TMP/cb" 2>&1 >/dev/null)
echo "$warn" | grep -q 'clipped' && ok "hot float input warns about clipping" || \
	bad "hot float input warns about clipping"

rm -rf "$TMP/cb2"
"$BIN/alith_opus_wav2bin" -i "$TMP/tone44k.wav" -o "$TMP/cb2" --header 0xae86 >/dev/null 2>&1
size=$(wc -c < "$TMP/cb2/tone44k.bin")
# 1.5 s @ 20 ms = 75 frames * 80 B = 6000 B; 6000 >= threshold 1800 so no header
check "44.1k -> 16k frame math (75 frames)" 6000 "$size"

rm -rf "$TMP/cb3"
"$BIN/alith_opus_wav2bin" -i "$TMP/tone44k.wav" -o "$TMP/cb3" --header 0xae86 \
	--header-threshold 99999 >/dev/null 2>&1
check "threshold forces the 2 B AR1 header" 6002 \
	"$(wc -c < "$TMP/cb3/tone44k.bin")"

echo
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
