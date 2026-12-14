$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
Push-Location $PSScriptRoot
try {
    $options = @('-S', '.', '-B', 'build', '-G', 'Visual Studio 17 2022', '-A', 'x64')
    $vsPath = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools"
    if ($env:CHATGPT_LAUNCHER_VS_INSTANCE) {
        $options += "-DCMAKE_GENERATOR_INSTANCE=$env:CHATGPT_LAUNCHER_VS_INSTANCE"
    } elseif ((Test-Path -LiteralPath "$vsPath\VC\Tools\MSVC\14.44.35207") -and
              !(Test-Path -LiteralPath 'build\CMakeCache.txt')) {
        $options += "-DCMAKE_GENERATOR_INSTANCE=$($vsPath.Replace('\','/')),version=17.14.36310.24"
    }
    cmake @options
    if ($LASTEXITCODE) { throw "配置失败" }
    cmake --build build --config Release --parallel
    if ($LASTEXITCODE) { throw "编译失败" }
    cmake --install build --config Release --prefix build/stage
    if ($LASTEXITCODE) { throw "组装失败" }
    python tools/gpkg.py pack --src build/stage --out dist --min-app-version 1.3.0
    if ($LASTEXITCODE) { throw "打包失败" }
} finally { Pop-Location }
