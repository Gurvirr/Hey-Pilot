# Downloads the vendored dependencies that are not committed to git:
#   - sherpa-onnx prebuilt (win-x64, shared, /MD Release)  -> third_party/
#   - English GigaSpeech KWS model                          -> models/
# Optionally regenerates assets/pilot_keywords.txt from assets/pilot_keywords_raw.txt.
#
# Usage: ./scripts/fetch_deps.ps1

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

$SHERPA_VER = "v1.13.2"
$SHERPA_PKG = "sherpa-onnx-$SHERPA_VER-win-x64-shared-MD-Release"
$KWS_PKG    = "sherpa-onnx-kws-zipformer-gigaspeech-3.3M-2024-01-01"

New-Item -ItemType Directory -Force third_party, models | Out-Null

if (-not (Test-Path "third_party/$SHERPA_PKG")) {
    Write-Host "Downloading sherpa-onnx prebuilt..."
    curl.exe -sL -o third_party/sherpa.tar.bz2 `
        "https://github.com/k2-fsa/sherpa-onnx/releases/download/$SHERPA_VER/$SHERPA_PKG.tar.bz2"
    tar -xf third_party/sherpa.tar.bz2 -C third_party
    Remove-Item third_party/sherpa.tar.bz2
} else { Write-Host "sherpa-onnx already present." }

if (-not (Test-Path "models/$KWS_PKG")) {
    Write-Host "Downloading English KWS model..."
    curl.exe -sL -o models/kws.tar.bz2 `
        "https://github.com/k2-fsa/sherpa-onnx/releases/download/kws-models/$KWS_PKG.tar.bz2"
    tar -xf models/kws.tar.bz2 -C models
    Remove-Item models/kws.tar.bz2
} else { Write-Host "KWS model already present." }

if (-not (Test-Path "models/silero_vad.onnx")) {
    Write-Host "Downloading Silero VAD model..."
    curl.exe -sL -o models/silero_vad.onnx `
        "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx"
} else { Write-Host "Silero VAD model already present." }

$STT_PKG = "sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8"
if (-not (Test-Path "models/$STT_PKG")) {
    Write-Host "Downloading Parakeet-TDT-0.6b-v2 int8 STT model (~480 MB)..."
    curl.exe -sL -o models/parakeet.tar.bz2 `
        "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/$STT_PKG.tar.bz2"
    tar -xf models/parakeet.tar.bz2 -C models
    Remove-Item models/parakeet.tar.bz2
} else { Write-Host "Parakeet STT model already present." }

# Regenerate wake keywords (requires Python + sentencepiece).
$bpe = "models/$KWS_PKG/bpe.model"
if ((Get-Command python -ErrorAction SilentlyContinue) -and (Test-Path $bpe)) {
    Write-Host "Regenerating assets/pilot_keywords.txt..."
    $env:PYTHONUTF8 = 1
    python -m pip install -q sentencepiece 2>&1 | Out-Null
    @"
import sentencepiece as spm
sp = spm.SentencePieceProcessor(); sp.load(r'$bpe')
out = []
for line in open('assets/pilot_keywords_raw.txt', encoding='utf-8'):
    t = line.strip()
    if not t: continue
    toks = ' '.join(sp.encode(t, out_type=str))
    out.append(f"{toks} @{t.replace(' ', '_')}")
open('assets/pilot_keywords.txt', 'w', encoding='utf-8').write('\n'.join(out) + '\n')
print('wrote assets/pilot_keywords.txt')
"@ | Set-Content -Encoding utf8 _gen.py
    python _gen.py
    Remove-Item _gen.py
}

Write-Host "Done."
