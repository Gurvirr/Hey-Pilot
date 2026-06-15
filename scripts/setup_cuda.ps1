# Enables the GPU (CUDA) path for Pilot's STT.
#
# The sherpa-onnx CUDA build ships the ONNX Runtime CUDA provider but NOT the
# CUDA 12.x / cuDNN 9.x runtime DLLs it depends on (cudart64_12, cublas64_12,
# cublasLt64_12, cufft64_11, cudnn64_9, ...). This script fetches those DLLs via
# NVIDIA's pip wheels (no full CUDA Toolkit / NVIDIA login needed) and copies
# them next to the CUDA-built executables.
#
# Prereqs: NVIDIA GPU + driver (you have a 3060 Ti), Python, and a CUDA build in
# build-cuda/ (configure with:  cmake -S . -B build-cuda -G Ninja
#   -DSHERPA_DIR=third_party/sherpa-onnx-v1.13.2-cuda-12.x-cudnn-9.x-win-x64-cuda).
#
# Usage: ./scripts/setup_cuda.ps1

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$dest = Join-Path $root "build-cuda"
if (-not (Test-Path $dest)) { throw "build-cuda/ not found. Configure+build the CUDA target first." }

Write-Host "Installing CUDA 12.x + cuDNN 9.x runtime wheels..."
python -m pip install --upgrade `
    nvidia-cuda-runtime-cu12 nvidia-cublas-cu12 nvidia-cufft-cu12 nvidia-cudnn-cu12

$nvdir = (python -c "import nvidia, os; print(os.path.dirname(nvidia.__file__))").Trim()
if (-not (Test-Path $nvdir)) { throw "nvidia wheel dir not found at $nvdir" }

$dlls = Get-ChildItem -Path $nvdir -Recurse -Filter *.dll -ErrorAction SilentlyContinue
foreach ($d in $dlls) { Copy-Item $d.FullName $dest -Force }
Write-Host "Copied $($dlls.Count) CUDA/cuDNN DLLs to $dest"
Write-Host "Now run with provider=cuda, e.g.:"
Write-Host "  ./build-cuda/pilot_transcribe.exe <model_dir> <wav> cuda"
