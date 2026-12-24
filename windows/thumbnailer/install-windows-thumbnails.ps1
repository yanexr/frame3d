param(
    [switch]$Uninstall,
    [switch]$WithProperties,
    [string]$DllPath = (Join-Path $PSScriptRoot "frame3d_thumb.dll")
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path $DllPath)) {
    throw "Could not find $DllPath. Build with -DFRAME3D_BUILD_WIN_THUMBNAILER=ON first."
}

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)

if ($WithProperties -and -not $isAdmin) {
    Write-Host "Registering sortable Windows Explorer 3D metadata columns requires Administrator elevation (UAC)..."
    $elevCmd = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -DllPath `"$DllPath`" -WithProperties"
    if ($Uninstall) { $elevCmd += " -Uninstall" }
    $elev = Start-Process -FilePath "powershell.exe" -ArgumentList $elevCmd -Verb RunAs -Wait -PassThru
    exit $elev.ExitCode
}

$regCmd = if ($Uninstall) { "/u /s `"$DllPath`"" } else { "/s `"$DllPath`"" }
$proc = Start-Process -FilePath "regsvr32.exe" -ArgumentList $regCmd -Wait -PassThru
if ($proc.ExitCode -ne 0) {
    throw "regsvr32 failed with exit code $($proc.ExitCode)"
}

# Refresh Windows Explorer icon, thumbnail, and property associations
Start-Process -FilePath "ie4uinit.exe" -ArgumentList "-show" -NoNewWindow -Wait -ErrorAction SilentlyContinue

if ($Uninstall) {
    Write-Host "Unregistered Frame3D Windows Explorer shell extension."
} elseif ($isAdmin) {
    Write-Host "Registered Frame3D Windows Explorer thumbnails + sortable 3D metadata columns (Triangles, Vertices, 3D Dimensions, Textures, Animations) for .glb .gltf .obj .fbx .stl .ply .3mf .usdz .usd .usda .usdc"
} else {
    Write-Host "Registered Frame3D Windows Explorer thumbnails (per-user, no admin) for .glb .gltf .obj .fbx .stl .ply .3mf .usdz .usd .usda .usdc"
    Write-Host "Tip: Run again with -WithProperties (triggers one-time UAC) to also enable sortable Explorer columns (Triangles, Vertices, 3D Dimensions, Textures, Animations)."
}
