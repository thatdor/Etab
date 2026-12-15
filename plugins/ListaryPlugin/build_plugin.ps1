param(
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$pluginDir = $PSScriptRoot
$outDir = Join-Path $pluginDir "bin\$Config\net48"
New-Item -ItemType Directory -Path $outDir -Force | Out-Null

$dotnetCmd = Get-Command dotnet -ErrorAction SilentlyContinue
if ($dotnetCmd) {
    $sdks = & dotnet --list-sdks 2>$null
    if ($sdks) {
        & dotnet build (Join-Path $pluginDir "Listary.FileAppPlugin.Etab.csproj") -c $Config
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        exit 0
    }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -property installationPath
$csc = Join-Path $vsPath "MSBuild\Current\Bin\Roslyn\csc.exe"
if (-not (Test-Path $csc)) {
    $csc = "C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
}
if (-not (Test-Path $csc)) {
    throw "No C# compiler (dotnet SDK or Roslyn csc.exe) found."
}

$pkgCache = Join-Path $pluginDir "obj\nupkg_cache"
$refDll = Join-Path $pkgCache "lib\net48\Listary.FileAppPlugin.dll"
if (-not (Test-Path $refDll)) {
    New-Item -ItemType Directory -Path $pkgCache -Force | Out-Null
    $zipPath = Join-Path $pkgCache "Listary.FileAppPlugin.1.0.0.zip"
    Invoke-WebRequest -Uri "https://www.nuget.org/api/v2/package/Listary.FileAppPlugin/1.0.0" -OutFile $zipPath
    Expand-Archive -Path $zipPath -DestinationPath $pkgCache -Force
    Remove-Item -Path $zipPath -Force -ErrorAction SilentlyContinue
}

$fxDir = "C:\Windows\Microsoft.NET\Framework64\v4.0.30319"
$outDll = Join-Path $outDir "Listary.FileAppPlugin.Etab.dll"
$optFlag = if ($Config -eq "Release") { "/optimize+" } else { "/debug+" }

& $csc /nologo /target:library /langversion:latest $optFlag "/out:$outDll" `
    "/r:$refDll" `
    "/r:$fxDir\System.dll" `
    "/r:$fxDir\System.Core.dll" `
    "/r:$fxDir\System.Runtime.Serialization.dll" `
    (Join-Path $pluginDir "EtabIpcClient.cs") `
    (Join-Path $pluginDir "EtabPlugin.cs") `
    (Join-Path $pluginDir "EtabWindow.cs") `
    (Join-Path $pluginDir "EtabTab.cs")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Copy-Item -Path $refDll -Destination (Join-Path $outDir "Listary.FileAppPlugin.dll") -Force
Write-Output "Built: $outDll"
