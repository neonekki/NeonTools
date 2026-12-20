# Copies the built Hub and the Windows App SDK files it loads into <dest>, without debug files
# or the ~80 WinUI language folders it does not use (the strings fall back to en-us).
param([Parameter(Mandatory = $true)][string]$Dest)
$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot 'x64\Release'
if (Test-Path $Dest) { Remove-Item $Dest -Recurse -Force }
New-Item -ItemType Directory $Dest | Out-Null
Get-ChildItem $src -File | Where-Object { $_.Extension -notin '.pdb', '.lib', '.exp', '.obj', '.ilk' } |
    Copy-Item -Destination $Dest
Get-ChildItem $src -Directory |
    Where-Object { $_.Name -notmatch '^[a-z]{2,3}(-[A-Za-z]{2,4})+$' -or $_.Name -ieq 'en-us' } |
    ForEach-Object { Copy-Item $_.FullName $Dest -Recurse }
