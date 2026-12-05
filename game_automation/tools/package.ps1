param(
  [Parameter(Mandatory=$true)][string]$Runner,
  [Parameter(Mandatory=$true)][string]$QtBin,
  [string]$VCRuntimeDirectory = '',
  [string]$Ide = '',
  [string]$Destination = (Join-Path $PSScriptRoot '../../build/game-runner-dist')
)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$runnerPath = [IO.Path]::GetFullPath($Runner)
$source = Split-Path -Parent $runnerPath
$Destination = [IO.Path]::GetFullPath($Destination)
if((Test-Path -LiteralPath $Destination) -or (Test-Path -LiteralPath ($Destination+'.zip'))) {
  throw "Choose a new output path: $Destination"
}
New-Item -ItemType Directory -Path $Destination | Out-Null
Copy-Item -LiteralPath $runnerPath -Destination $Destination

# 可选 IDE 与 runner 同目录部署，用户启动后即可使用可视化工作区。
if($Ide) {
  $idePath = [IO.Path]::GetFullPath($Ide)
  if(!(Test-Path -LiteralPath $idePath)) { throw "IDE executable does not exist: $idePath" }
  Copy-Item -LiteralPath $idePath -Destination $Destination
  $ideDirectory = Split-Path -Parent $idePath
  foreach($name in @('libmysql.dll','libssl-3-x64.dll','libcrypto-3-x64.dll')) {
    $dependency = Join-Path $ideDirectory $name
    if(!(Test-Path -LiteralPath $dependency)) { throw "Missing IDE dependency: $dependency" }
    Copy-Item -LiteralPath $dependency -Destination $Destination
  }
  & (Join-Path $QtBin 'windeployqt.exe') --release --no-translations --no-opengl-sw --dir $Destination $idePath
  if($LASTEXITCODE -ne 0) { throw 'IDE windeployqt failed' }
  Copy-Item -LiteralPath (Join-Path $repo 'game_automation/VISUAL_GUIDE.md') -Destination $Destination
}

# Qt 分析静态导入表；显式加载的推理 DLL 另外部署。
& (Join-Path $QtBin 'windeployqt.exe') --release --no-translations --no-opengl-sw --dir $Destination $runnerPath
if($LASTEXITCODE -ne 0) { throw 'windeployqt failed' }
foreach($name in @('onnxruntime.dll','onnxruntime_providers_shared.dll','DirectML.dll')) {
  $path = Join-Path $source $name
  if(Test-Path -LiteralPath $path) { Copy-Item -LiteralPath $path -Destination $Destination }
}
# 声明文件也是运行时资产，不能依赖开发机 PROJECT_SOURCE_DIR/file。
New-Item -ItemType Directory -Path (Join-Path $Destination 'file') | Out-Null
Copy-Item -LiteralPath (Join-Path $repo 'file/builtin.d.ac') -Destination (Join-Path $Destination 'file')
Copy-Item -LiteralPath (Join-Path $repo 'game_automation/README.md') -Destination $Destination
Copy-Item -LiteralPath (Join-Path $repo 'game_automation/COMPATIBILITY.md') -Destination $Destination
New-Item -ItemType Directory -Path (Join-Path $Destination 'tools') | Out-Null
foreach($name in @('probe_client.py','evaluate_model.py','validate_dataset.py','prune_results.py')) {
  Copy-Item -LiteralPath (Join-Path $repo "game_automation/tools/$name") -Destination (Join-Path $Destination 'tools')
}
Copy-Item -LiteralPath (Join-Path $repo 'game_automation/script/examples') -Destination $Destination -Recurse
Copy-Item -LiteralPath (Join-Path $repo 'game_automation/script/lib') -Destination $Destination -Recurse
Copy-Item -LiteralPath (Join-Path $repo 'game_automation/script/release_gates.example.json') -Destination $Destination
New-Item -ItemType Directory -Path (Join-Path $Destination 'licenses') | Out-Null
$licenses = @(
  (Join-Path $repo 'build/game-deps/opencv-install/LICENSE'),
  (Join-Path $repo 'build/game-deps/onnxruntime-directml/LICENSE'),
  (Join-Path $repo 'build/game-deps/onnxruntime-directml/ThirdPartyNotices.txt'),
  (Join-Path $repo 'build/game-deps/directml/LICENSE.txt'),
  (Join-Path $repo 'build/game-deps/directml/LICENSE-CODE.txt'),
  (Join-Path $repo 'build/game-deps/directml/ThirdPartyNotices.txt')
)
foreach($path in $licenses) {
  if(Test-Path -LiteralPath $path) {
    $name = (Split-Path -Leaf (Split-Path -Parent $path)) + '-' + (Split-Path -Leaf $path)
    Copy-Item -LiteralPath $path -Destination (Join-Path $Destination "licenses/$name")
  }
}
$qtLicenses = [IO.Path]::GetFullPath((Join-Path $QtBin '../../Src/LICENSES'))
if(Test-Path -LiteralPath $qtLicenses) {
  Copy-Item -LiteralPath $qtLicenses -Destination (Join-Path $Destination 'licenses/qt') -Recurse
}
if(!$VCRuntimeDirectory) {
  $cache = Join-Path $repo 'build/game-vision/CMakeCache.txt'
  if(Test-Path -LiteralPath $cache) {
    $line = Get-Content -LiteralPath $cache -Encoding utf8 |
      Where-Object { $_.StartsWith('CMAKE_GENERATOR_INSTANCE:INTERNAL=') } | Select-Object -First 1
    if($line) {
      $vsRoot = $line.Substring('CMAKE_GENERATOR_INSTANCE:INTERNAL='.Length)
      $redist = Join-Path $vsRoot 'VC/Redist/MSVC'
      $candidate = Get-ChildItem -LiteralPath $redist -Directory |
        Where-Object { $_.Name -match '^[0-9]+[.][0-9]+[.][0-9]+$' } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
      if($candidate) { $VCRuntimeDirectory = Join-Path $candidate.FullName 'x64/Microsoft.VC143.CRT' }
    }
  }
}
if(!$VCRuntimeDirectory -or !(Test-Path -LiteralPath $VCRuntimeDirectory)) {
  throw 'Provide -VCRuntimeDirectory for the redistributable x64 CRT DLLs'
}
Get-ChildItem -LiteralPath $VCRuntimeDirectory -Filter '*.dll' | ForEach-Object {
  Copy-Item -LiteralPath $_.FullName -Destination $Destination
}
$version = & (Join-Path $Destination 'game_runner.exe') --version --json
if($LASTEXITCODE -ne 0) { throw 'Packaged runner cannot start' }
$version | Set-Content -LiteralPath (Join-Path $Destination 'capabilities.json') -Encoding utf8
$quickStart = @'
Run offline examples:
  game_runner.exe --run examples/offline --output results

Observe the configured game without sending input:
  game_runner.exe --run examples/world_of_warcraft/window_smoke.gcase --output results

Edit each manifest target to match your client language/version first.
UI/input examples stay skipped until your own templates and recovery scripts are ready.
See README.md for source builds, model metadata and verification boundaries.
'@
if($Ide) { $quickStart = "Open auto_code.exe, then Workspace > Game testing. See VISUAL_GUIDE.md." + [Environment]::NewLine + $quickStart }
$quickStart | Set-Content -LiteralPath (Join-Path $Destination 'QUICKSTART.txt') -Encoding utf8
$inventory = Get-ChildItem -LiteralPath $Destination -Recurse -File | ForEach-Object {
  [pscustomobject]@{
    path=[IO.Path]::GetRelativePath($Destination,$_.FullName)
    bytes=$_.Length
    sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
  }
}
$inventory | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $Destination 'inventory.json') -Encoding utf8
Compress-Archive -Path (Join-Path $Destination '*') -DestinationPath ($Destination+'.zip')
Get-Item -LiteralPath ($Destination+'.zip') | Select-Object FullName,Length
