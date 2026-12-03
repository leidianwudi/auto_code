param([string]$Root = (Join-Path $PSScriptRoot '../../build/game-deps'))
$ErrorActionPreference = 'Stop'
$Root = [IO.Path]::GetFullPath($Root)
New-Item -ItemType Directory -Path $Root -Force | Out-Null

# 固定上游版本；依赖仅写入独立构建目录，不修改系统安装或环境变量。
$packages = @(
  @{ Hash='FA3FAF7581F1FA943C9E670CF57DD6BA1C5B4178F363A188A2C8BFF1EB28B7E4'; Name='opencv-4.12.0'; File='opencv-4.12.0.zip'; Url='https://codeload.github.com/opencv/opencv/zip/refs/tags/4.12.0' },
  @{ Hash='4E7CB7DDCE8CF837A7A75DC029209B520CA0101470FCDF275C1F49736A3615B9'; Name='directml'; File='directml.zip'; Url='https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/1.15.4/microsoft.ai.directml.1.15.4.nupkg' },
  @{ Hash='57E9F11B73437BEF7A309496135D4C1F96B1A8E9DDBA60013FA27BFC1D788681'; Name='onnxruntime-directml'; File='onnxruntime-directml.zip'; Url='https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/1.24.4/microsoft.ml.onnxruntime.directml.1.24.4.nupkg' }
)
foreach($package in $packages) {
  $archive = Join-Path $Root $package.File
  $destination = Join-Path $Root $package.Name
  if(!(Test-Path -LiteralPath $archive)) { Invoke-WebRequest -Uri $package.Url -OutFile $archive }
  if((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $package.Hash) {
    throw "SHA-256 mismatch for $archive"
  }
  if(!(Test-Path -LiteralPath $destination)) {
    Expand-Archive -LiteralPath $archive -DestinationPath $destination
  }
  Get-FileHash -LiteralPath $archive -Algorithm SHA256 | Select-Object Path,Hash
}
Write-Output "Dependency sources prepared in $Root"
