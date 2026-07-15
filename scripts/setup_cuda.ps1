# enables the gpu (cuda) path for pilot stt.
#
# the cuda build of sherpa-onnx needs extra cuda 12.x and cudnn 9.x runtime dlls.
# this script pulls those dlls from nvidia pip wheels and copies them next to
# the executables, bypassing the full cuda toolkit installer.
#
# prereqs: nvidia gpu, python, and a cuda build in build-cuda/
#
# usage: ./scripts/setup_cuda.ps1

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$dest = Join-Path $root "build-cuda"
if (-not (Test-Path $dest)) { throw "build-cuda/ not found. Configure+build the CUDA target first." }

Write-Host "Installing CUDA 12.x + cuDNN 9.x runtime wheels..."
python -m pip install --upgrade `
    nvidia-cuda-runtime-cu12 nvidia-cublas-cu12 nvidia-cufft-cu12 nvidia-cudnn-cu12

$nvdir = (python -c "import nvidia; print(list(nvidia.__path__)[0])").Trim()
if (-not (Test-Path $nvdir)) { throw "nvidia wheel dir not found at $nvdir" }

$dlls = Get-ChildItem -Path $nvdir -Recurse -Filter *.dll -ErrorAction SilentlyContinue
foreach ($d in $dlls) { Copy-Item $d.FullName $dest -Force }
Write-Host "Copied $($dlls.Count) CUDA/cuDNN DLLs to $dest"
Write-Host "Now run with provider=cuda, e.g.:"
Write-Host "  ./build-cuda/pilot_transcribe.exe <model_dir> <wav> cuda"
