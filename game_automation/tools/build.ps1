param(
  [string]$CMake = 'cmake',
  [string]$QtRoot = $env:QT_HOME,
  [switch]$CoreOnly,
  [switch]$WithIde
)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$deps = Join-Path $repo 'build/game-deps'
$build = Join-Path $repo $(if($CoreOnly){ 'build/game-core' } else { 'build/game-vision' })

# 对各工具返回码立即报错，不能把失败的构建当成成功交付。
function Invoke-CMake([string[]]$Arguments) {
  & $CMake @Arguments
  if($LASTEXITCODE -ne 0) { throw "CMake failed with exit code $LASTEXITCODE" }
}

if(!(Get-Command $CMake -ErrorAction SilentlyContinue)) {
  $cache = Join-Path $repo 'build/CMakeCache.txt'
  if(Test-Path -LiteralPath $cache) {
    $line = Get-Content -LiteralPath $cache -Encoding utf8 |
      Where-Object { $_.StartsWith('CMAKE_COMMAND:INTERNAL=') } | Select-Object -First 1
    if($line) { $CMake = $line.Substring('CMAKE_COMMAND:INTERNAL='.Length) }
  }
}
if(!$CoreOnly) {
  & (Join-Path $PSScriptRoot 'setup_dependencies.ps1') -Root $deps
  $opencvBuild = Join-Path $deps 'opencv-build'
  $opencvInstall = Join-Path $deps 'opencv-install'
  Invoke-CMake @('-S', (Join-Path $deps 'opencv-4.12.0/opencv-4.12.0'),
    '-B', $opencvBuild, '-G', 'Visual Studio 17 2022', '-A', 'x64',
    '-DBUILD_LIST=core,imgproc,imgcodecs', '-DBUILD_SHARED_LIBS=OFF',
    '-DBUILD_WITH_STATIC_CRT=OFF', '-DBUILD_TESTS=OFF', '-DBUILD_PERF_TESTS=OFF',
    '-DBUILD_EXAMPLES=OFF', '-DBUILD_opencv_apps=OFF', '-DWITH_IPP=OFF',
    '-DWITH_OPENCL=OFF', '-DWITH_FFMPEG=OFF', '-DWITH_MSMF=OFF',
    '-DWITH_OPENEXR=OFF', '-DWITH_WEBP=OFF', '-DWITH_TIFF=OFF', '-DWITH_JASPER=OFF',
    '-DWITH_PROTOBUF=OFF', '-DCPU_DISPATCH=', "-DCMAKE_INSTALL_PREFIX=$opencvInstall")
  # 4.12 的静态导出配置引用 ade，即使仅构建三个模块也需显式产出。
  Invoke-CMake @('--build', $opencvBuild, '--config', 'Release', '--target', 'INSTALL', 'ade', '--parallel', '6')
  Invoke-CMake @('--install', $opencvBuild, '--config', 'Release')
}
$arguments = @('-S', $repo, '-B', $build, '-G', 'Visual Studio 17 2022', '-A', 'x64',
  "-DAC_BUILD_IDE=$($WithIde.IsPresent)", "-DGAME_WITH_VISION=$(!$CoreOnly)")
if($QtRoot) { $arguments += "-DCMAKE_PREFIX_PATH=$QtRoot" }
if(!$CoreOnly) {
  $arguments += "-DOpenCV_DIR=$(Join-Path $deps 'opencv-install/x64/vc17/staticlib')"
  $arguments += "-DGAME_ORT_ROOT=$(Join-Path $deps 'onnxruntime-directml')"
  $arguments += "-DGAME_DIRECTML_ROOT=$(Join-Path $deps 'directml')"
}
Invoke-CMake $arguments
$targets = @('game_runner')
if($WithIde) { $targets += @('auto_code','auto_code_tests','auto_code_window_tests','game_ui_tests','game_visual_ui_tests') }
Invoke-CMake (@('--build', $build, '--config', 'Release', '--target') + $targets + @('--parallel','6'))
Write-Output "Runner: $(Join-Path $build 'Release/game_runner.exe')"
