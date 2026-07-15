# setup script to download models and the sherpa-onnx runtime.
# run once after cloning. safe to re-run (skips existing files).
#
# usage: ./scripts/fetch_deps.ps1

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

New-Item -ItemType Directory -Force third_party, models | Out-Null

$SHERPA_VER = "v1.13.2"
$SHERPA_PKG = "sherpa-onnx-$SHERPA_VER-win-x64-shared-MD-Release"
$KWS_PKG    = "sherpa-onnx-kws-zipformer-gigaspeech-3.3M-2024-01-01"
$STT_PKG    = "sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8"
$TTS_PKG    = "kokoro-int8-en-v0_19"

function Get-File($url, $dest) {
    Write-Host "  <- $([System.IO.Path]::GetFileName($dest))"
    curl.exe -sL -o $dest $url
    if ((Get-Item $dest).Length -lt 1000) { throw "Download failed (got $(Get-Item $dest).Length bytes): $url" }
}

function Get-Tarball($url, $destDir) {
    $tmp = Join-Path $destDir "tmp.tar.bz2"
    Get-File $url $tmp
    tar -xf $tmp -C $destDir
    Remove-Item $tmp
}

# 1. sherpa-onnx runtime
if (-not (Test-Path "third_party/$SHERPA_PKG")) {
    Write-Host "[1/5] Downloading sherpa-onnx prebuilt (~19 MB)..."
    Get-Tarball "https://github.com/k2-fsa/sherpa-onnx/releases/download/$SHERPA_VER/$SHERPA_PKG.tar.bz2" third_party
} else { Write-Host "[1/5] sherpa-onnx already present." }

# 2. wake word model
if (-not (Test-Path "models/$KWS_PKG")) {
    Write-Host "[2/5] Downloading KWS model (~19 MB)..."
    Get-Tarball "https://github.com/k2-fsa/sherpa-onnx/releases/download/kws-models/$KWS_PKG.tar.bz2" models
} else { Write-Host "[2/5] KWS model already present." }

# 3. silero vad
if (-not (Test-Path "models/silero_vad.onnx")) {
    Write-Host "[3/5] Downloading Silero VAD (~0.6 MB)..."
    Get-File "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx" models/silero_vad.onnx
} else { Write-Host "[3/5] Silero VAD already present." }

# 4. parakeet stt
if (-not (Test-Path "models/$STT_PKG")) {
    Write-Host "[4/5] Downloading Parakeet STT (~460 MB — this takes a minute)..."
    Get-Tarball "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/$STT_PKG.tar.bz2" models
} else { Write-Host "[4/5] Parakeet STT already present." }

# 5. kokoro tts
if (-not (Test-Path "models/$TTS_PKG")) {
    Write-Host "[5/5] Downloading Kokoro TTS (~98 MB)..."
    Get-Tarball "https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/$TTS_PKG.tar.bz2" models
} else { Write-Host "[5/5] Kokoro TTS already present." }

# regenerate bpe wake keywords using sentencepiece
$bpe = "models/$KWS_PKG/bpe.model"
if ((Get-Command python -ErrorAction SilentlyContinue) -and (Test-Path $bpe)) {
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
"@ | Set-Content -Encoding utf8 _gen.py
    python _gen.py; Remove-Item _gen.py
}

Write-Host ""
Write-Host "Setup complete. Next steps:"
Write-Host "  1. Copy pilot.cfg.example to pilot.cfg and add your API keys (optional)."
Write-Host "  2. Run: .\build.ps1"
Write-Host "  3. Run: .\build\pilot_listen.exe"
